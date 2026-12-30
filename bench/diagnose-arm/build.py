# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""GitHub-only native ARM builds and temporary diagnostic interventions.

Product sources remain untouched. Timing libraries have no instrumentation.
The separate trace library sets a thread-local event bitmap without clocks,
atomics or per-call output; its measurements are mechanistic evidence only.
"""
import difflib
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
CONFIG_PATH = Path(__file__).with_name("config.json")
CONFIG = json.loads(CONFIG_PATH.read_text())
MALLOC = "src/glibc/malloc/malloc.c"
ARENA = "src/glibc/malloc/arena.c"
SMALL = "src/small.c"
WRAPPERS = "src/hymalloc.c"
FUNCTION_FILES = {
    "small_malloc_slow": SMALL, "small_free_slow": SMALL,
    "small_exchange": SMALL, "small_learn": SMALL,
    "small_make_room": SMALL, "small_release_idle": SMALL,
    "small_drain": SMALL, "small_slab_new": SMALL,
    "small_slab_remove": SMALL,
    "line_after_free": MALLOC, "line_measure": MALLOC,
    "line_prepare": MALLOC, "sysmalloc_mmap": MALLOC,
    "mmap_place": MALLOC, "heap_release": ARENA,
    "munmap_chunk": MALLOC, "_int_malloc": MALLOC,
    "line_last_thread": MALLOC,
}
INTERVENTIONS = {
    "current": "Unmodified current allocator and normal build flags.",
    "old": "Unmodified v0.3.0 allocator and normal build flags.",
    "line-hold": (
        "Suppress line_after_free maintenance and line_last_thread release; "
        "retain tree ownership, placement and ordinary release paths. "
        "The maintenance skip counter is reset to its existing maximum."
    ),
    "small-hold": (
        "Suppress small idle scans and new-slab debt repayment; retain "
        "ordinary pack exchange, full-pack return and slab ownership."
    ),
    "all-hold": "Combine line-hold and small-hold interventions.",
    "plain-mmap": (
        "Skip only initial mapped-block coloring/huge placement; retain "
        "the ordinary MMAP fallback, metadata and realloc handling."
    ),
    "small-off": (
        "Base-path control: prevent entry into the new small allocator from "
        "process startup, retaining wrappers and embedded glibc allocation. "
        "This changes the allocation path and is not learning-only removal."
    ),
    "trace": "Unmodified decisions with a diagnostic thread-local event bitmap.",
}


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def git(root, *args):
    return subprocess.check_output(["git", "-C", str(root), *args], text=True).strip()


def version(root):
    matches = re.findall(r'^#define HYMALLOC_VERSION "([^"]+)"$',
                         (root / "src/version.h").read_text(), re.M)
    if len(matches) != 1:
        raise ValueError("missing or duplicate library version")
    return matches[0]


def source_hashes(root):
    paths = [root / "Makefile", *sorted((root / "src").rglob("*"))]
    return {str(path.relative_to(root)): sha256(path) for path in paths if path.is_file()}


def prepend_function(root, filename, name, statement):
    path = root / filename
    text = path.read_text()
    # All pinned definitions have the name in column zero and a separate
    # opening brace. A call or prototype cannot match this complete pattern.
    pattern = re.compile(r"(?m)^" + re.escape(name) + r"\s*\([^;{}]*\)\n\{")
    matches = list(pattern.finditer(text))
    if len(matches) != 1:
        raise ValueError(f"expected one definition of {name}, found {len(matches)}")
    at = matches[0].end()
    path.write_text(text[:at] + "\n  /* Diagnostic-only intervention. */\n"
                    + statement + "\n" + text[at:])


def replace_once(root, filename, old, new):
    path = root / filename
    text = path.read_text()
    if text.count(old) != 1:
        raise ValueError(f"expected one transformation target in {filename}: {old!r}")
    path.write_text(text.replace(old, new, 1))


def apply_hold(root, name):
    if name in ("line-hold", "all-hold"):
        prepend_function(root, MALLOC, "line_after_free",
                         "  av->line_skip = TRIM_SKIP_MAX;\n  return;")
        prepend_function(root, MALLOC, "line_last_thread", "  return;")
    if name in ("small-hold", "all-hold"):
        prepend_function(root, SMALL, "small_release_idle",
                         "  small_skips = TRIM_SKIP_MAX;\n  return;")
        clear = "  small_owed = 0;\n  small_late = false;\n"
        prepend_function(root, SMALL, "small_pay", clear + "  return;")
        prepend_function(root, SMALL, "small_make_room", clear + "  return false;")
    if name == "plain-mmap":
        replace_once(root, MALLOC,
                     "if (extra_flags == 0 && size >= MMAP_PLACE_MIN)",
                     "if (false && extra_flags == 0 && size >= MMAP_PLACE_MIN)")
    if name == "small-off":
        prepend_function(root, SMALL, "small_enter", "  return false;")


TRACE_PREFIX = r'''/* Diagnostic-only tracing, before the allocator includes. */
#include <errno.h>
#include <stddef.h>
#include <sys/mman.h>

#ifndef MADV_POPULATE_WRITE
# define MADV_POPULATE_WRITE 23
#endif

static __thread unsigned long hymalloc_diagnostic_events
  __attribute__ ((tls_model ("initial-exec")));

__attribute__ ((visibility ("default"))) unsigned long
hymalloc_diagnostic_take_events (void)
{
  unsigned long result = hymalloc_diagnostic_events;
  hymalloc_diagnostic_events = 0;
  return result;
}

static int
hymalloc_diagnostic_madvise (void *address, size_t length, int advice)
{
  int drop = advice == MADV_DONTNEED || advice == MADV_FREE;
  if (drop)
    hymalloc_diagnostic_events |= 1UL << 18;
  if (advice == MADV_POPULATE_WRITE)
    hymalloc_diagnostic_events |= 1UL << 20;
  if (advice == MADV_HUGEPAGE)
    hymalloc_diagnostic_events |= 1UL << 22;
  int result = madvise (address, length, advice);
  int saved_errno = errno;
  if (result == 0 && drop)
    hymalloc_diagnostic_events |= 1UL << 19;
  if (result == 0 && advice == MADV_POPULATE_WRITE)
    hymalloc_diagnostic_events |= 1UL << 21;
  errno = saved_errno;
  return result;
}

#undef __madvise
#define __madvise hymalloc_diagnostic_madvise

'''


def apply_trace(root):
    events = CONFIG["events"]
    if events[:18] != list(FUNCTION_FILES) or events[18:] != [
            "madvise_drop_attempt", "madvise_drop_success",
            "madvise_populate_attempt", "madvise_populate_success",
            "madvise_huge_attempt"]:
        raise ValueError("event bit definitions differ from instrumentation")
    for bit, (name, filename) in enumerate(FUNCTION_FILES.items()):
        prepend_function(root, filename, name,
                         f"  hymalloc_diagnostic_events |= 1UL << {bit};")
    replace_once(root, WRAPPERS, '#include "malloc/malloc.c"',
                 TRACE_PREFIX + '#include "malloc/malloc.c"')


def record_sources(base, variant, name, metadata):
    original = source_hashes(base)
    changed = source_hashes(variant)
    differences = []
    for filename in sorted(set(original) | set(changed)):
        if original.get(filename) != changed.get(filename):
            differences.extend(difflib.unified_diff(
                (base / filename).read_text().splitlines(keepends=True),
                (variant / filename).read_text().splitlines(keepends=True),
                fromfile="a/" + filename, tofile="b/" + filename))
    (metadata / (name + ".patch")).write_text("".join(differences))
    (metadata / (name + ".source-sha256.json")).write_text(
        json.dumps({"base": original, "built": changed}, indent=2, sort_keys=True) + "\n")
    (metadata / (name + ".Makefile")).write_bytes((variant / "Makefile").read_bytes())
    return changed


def build_library(source, name, destination, metadata):
    command = ["make", "-B", "CC=gcc", "CXX=g++", "CFLAGS=-O2 -g", "LDFLAGS=",
               "libhymalloc.so"]
    (metadata / (name + ".build-command.json")).write_text(
        json.dumps({"argv": command, "flags": "normal Makefile; -O2 -g"}, indent=2) + "\n")
    with (metadata / (name + ".build.log")).open("w") as log:
        subprocess.run(command, cwd=source, stdout=log, stderr=subprocess.STDOUT, check=True)
    shutil.copy2(source / "libhymalloc.so", destination)
    for mode, arguments in (("dynamic", ["-d"]), ("symbols", ["--dyn-syms", "-W"])):
        with (metadata / (name + "." + mode)).open("w") as out:
            subprocess.run(["readelf", *arguments, str(destination)], stdout=out, check=True)


def main():
    if os.environ.get("GITHUB_ACTIONS") != "true":
        raise SystemExit("Build this diagnosis only in GitHub Actions.")
    if Path.cwd().resolve() != ROOT or platform.machine() != CONFIG["architecture"]:
        raise SystemExit("Run from the repository root on native ARM64.")
    current_commit = git(ROOT, "rev-parse", "HEAD")
    old = ROOT / "old"
    for source, identity in ((ROOT, CONFIG["current"]), (old, CONFIG["old"])):
        if git(source, "rev-parse", "HEAD:src") != identity["src_tree"]:
            raise ValueError("source tree differs from the pinned allocator")
        if version(source) != identity["version"]:
            raise ValueError("library version differs from the pinned allocator")
        if "commit" in identity and git(source, "rev-parse", "HEAD") != identity["commit"]:
            raise ValueError("old checkout differs from the pinned release")
        subprocess.run(["git", "-C", str(source), "diff", "--exit-code", "HEAD",
                        "--", "src", "Makefile"], check=True)

    sys.path.insert(0, str(ROOT / "bench/compare"))
    from prepare import check_original
    original_bytes, fixed = check_original(ROOT / "bundle")
    origin = CONFIG["fixed_bundle"]
    if (hashlib.sha256(original_bytes).hexdigest() != origin["manifest_sha256"]
            or fixed["source_commit"] != origin["source_commit"]):
        raise ValueError("fixed bundle differs from the diagnostic plan")

    output = ROOT / "diagnosis"
    libraries = output / "lib"
    metadata = output / "metadata"
    libraries.mkdir(parents=True, exist_ok=False)
    metadata.mkdir(parents=True, exist_ok=False)
    (metadata / "config.json").write_bytes(CONFIG_PATH.read_bytes())
    (metadata / "fixed-manifest.json").write_bytes(original_bytes)
    with (metadata / "tools.txt").open("w") as log:
        for command in (["gcc", "--version"], ["g++", "--version"],
                        ["make", "--version"], ["uname", "-a"]):
            subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, check=True)

    records = {}
    # The ordinary current and release builds are untouched. Controlled
    # variants get private source copies outside the final tarball.
    for name, source in (("current", ROOT), ("old", old)):
        record_sources(source, source, name, metadata)
        destination = libraries / (name + ".so")
        build_library(source, name, destination, metadata)
        records[name] = {"path": str(destination.relative_to(ROOT)),
                         "version": version(source), "sha256": sha256(destination),
                         "intervention": INTERVENTIONS[name], "traced": False}

    with tempfile.TemporaryDirectory(prefix="hymalloc-diagnosis-",
                                     dir=os.environ["RUNNER_TEMP"]) as temporary:
        for name in ("line-hold", "small-hold", "all-hold", "plain-mmap", "small-off", "trace"):
            source = Path(temporary) / name
            source.mkdir()
            shutil.copy2(ROOT / "Makefile", source / "Makefile")
            shutil.copytree(ROOT / "src", source / "src")
            if name == "trace":
                apply_trace(source)
            else:
                apply_hold(source, name)
            changed = record_sources(ROOT, source, name, metadata)
            if changed == source_hashes(ROOT):
                raise ValueError("diagnostic intervention did not change any source")
            destination = libraries / (name + ".so")
            build_library(source, name, destination, metadata)
            records[name] = {"path": str(destination.relative_to(ROOT)),
                             "version": CONFIG["current"]["version"],
                             "sha256": sha256(destination),
                             "intervention": INTERVENTIONS[name], "traced": name == "trace"}

    manifest = {"schema": 1, "current_commit": current_commit,
                "src_tree": CONFIG["current"]["src_tree"],
                "old_commit": CONFIG["old"]["commit"],
                "libraries": records, "events": CONFIG["events"],
                "fixed_manifest": fixed, "sha256": {}}
    for filename, expected in fixed["sha256"].items():
        manifest["sha256"]["bundle/" + filename] = expected
    for path in sorted(output.rglob("*")):
        if path.is_file():
            manifest["sha256"][str(path.relative_to(ROOT))] = sha256(path)
    (output / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    print("Built eight diagnostic libraries; helpers and GitHub checks remain to be sealed.", flush=True)


if __name__ == "__main__":
    main()

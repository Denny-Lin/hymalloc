# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""GitHub-only native builds of isolated payload-prefetch interventions.

Every allocator is built from a private copy with the ordinary Makefile.
The fixed runtime and primary benchmark executables remain unchanged.
Prefetch instructions are retained as disassembly, not assumed to differ.
"""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile


ROOT = Path(__file__).resolve().parents[2]
CONFIG_PATH = Path(__file__).with_name("config.json")
CONFIG = json.loads(CONFIG_PATH.read_text())
SMALL = "src/small.c"
HINT = "  __builtin_prefetch (top[-1], 1);"
FAMILIES = ("old", "current", "read-hint", "l2-hint", "pack-read")
INTERVENTIONS = {
    "old": "Unmodified v0.3.0, ordinary Makefile and GCC -O2 -g.",
    "current": "Unmodified frozen current source, ordinary Makefile and GCC -O2 -g.",
    "read-hint": (
        "Change only the next-block prefetch access hint from write to read; "
        "retain its target, count and default locality."
    ),
    "l2-hint": (
        "Keep the next-block write hint and target, requesting GCC locality 2 "
        "rather than implicit locality 3. The actual instruction may be identical."
    ),
    "pack-read": (
        "Retain the existing fast-path hint. At the three small_malloc_slow "
        "pack activations, add one read-prefetch per valid pointer in mem[0..n). "
        "No payload expansion, pointer reordering or free-path hook."
    ),
}

PACK_HELPER = r'''/* TO LEARN: the incoming count n is the existing refill count, which grows
   with demand; no new machine-specific lookahead is selected here. The valid
   pointers are mem[0] through mem[n - 1]. The NULL sentinel is the separate
   zero member before mem[], so mem[n] must never be inspected. These bounds
   are the pack protocol and cannot be learned. A zero count reads no pointer.
   GCC access hint 0 means read, and locality 3 is its ordinary temporal hint.
   They request only the line containing each block's first byte; actual line
   size and hint behavior belong to the CPU. Earlier hints may hide latency,
   but unused blocks may pollute caches and refill calls may take longer.
   Whether this is useful needs caller-inclusive timing on different workloads,
   rather than inferring payload accesses from malloc-only timings. */
static __always_inline void
small_prefetch_incoming_pack (const struct small_pack *pack, unsigned int n)
{
  for (unsigned int i = 0; i < n; i++)
    __builtin_prefetch (pack->mem[i], 0, 3);
}

'''


def load_module(name, path, dependencies=None):
    """Load the named helper by file, without importing another run.py."""
    spec = importlib.util.spec_from_file_location(name, path)
    if spec is None or spec.loader is None:
        raise ValueError("cannot load build helper: " + str(path))
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    saved = sys.path.copy()
    try:
        if dependencies is not None:
            sys.path.insert(0, str(dependencies))
        spec.loader.exec_module(module)
    finally:
        sys.path[:] = saved
    return module


def transform(helper, root, name):
    if name == "read-hint":
        helper.replace_once(root, SMALL, HINT,
            "  /* TO LEARN: GCC access hint 0 requests a read instead of the original\n"
            "     write hint 1. Target, count and implicit locality 3 are unchanged.\n"
            "     CPU handling can differ; compare caller-inclusive latency and\n"
            "     throughput before choosing a policy. No payload usage is inferred. */\n"
            "  __builtin_prefetch (top[-1], 0);")
    elif name == "l2-hint":
        helper.replace_once(root, SMALL, HINT,
            "  /* TO LEARN: GCC locality code 2 requests moderate temporal locality,\n"
            "     instead of default 3. Access hint 1 remains write. These are compiler\n"
            "     interface codes, not measured cache dimensions. Hardware may ignore\n"
            "     the distinction; inspect instructions and caller-inclusive results\n"
            "     across workloads before selecting a policy. */\n"
            "  __builtin_prefetch (top[-1], 1, 2);")
    elif name == "pack-read":
        path = root / SMALL
        text = path.read_text()
        begin_marker = "small_malloc_slow (unsigned int class)\n{"
        # Bound the function by the next definition, not prose whose spacing
        # differs from the pinned source. Keep the exact-match guards below.
        end_marker = ("\nstatic void __attribute_noinline__\n"
                      "small_free_slow (void *mem, unsigned int class)\n{")
        if text.count(begin_marker) != 1 or text.count(end_marker) != 1:
            raise ValueError("small_malloc_slow bounds changed")
        begin = text.index(begin_marker)
        end = text.index(end_marker, begin)
        original = text[begin:end]
        if original.count("small_use (") != 3:
            raise ValueError("expected three malloc-side pack activations")
        changed = original
        for old, new in (
                ("\t  small_use (s, pack, left, k);",
                 "\t  small_use (s, pack, left, k);\n"
                 "\t  small_prefetch_incoming_pack (pack, left);"),
                ("      small_use (s, other, k->pack, k);",
                 "      small_use (s, other, k->pack, k);\n"
                 "      small_prefetch_incoming_pack (other, k->pack);"),
                ("  small_use (s, pack, n, k);",
                 "  small_use (s, pack, n, k);\n"
                 "  small_prefetch_incoming_pack (pack, n);")):
            if changed.count(old) != 1:
                raise ValueError("pack activation changed: " + old)
            changed = changed.replace(old, new, 1)
        helper.replace_once(root, SMALL, original, changed)
        definition = "static void * __attribute_noinline__\n" + begin_marker
        helper.replace_once(root, SMALL, definition, PACK_HELPER + definition)
        if (root / SMALL).read_text().count(HINT) != 1:
            raise ValueError("pack intervention changed the existing fast hint")
    else:
        raise ValueError("unknown intervention")


def main():
    if os.environ.get("GITHUB_ACTIONS") != "true":
        raise SystemExit("Build this screen only in GitHub Actions.")
    arch = platform.machine()
    if Path.cwd().resolve() != ROOT or arch not in CONFIG["fixed_bundle"]["manifests"]:
        raise SystemExit("Run from the repository root on native x86-64 or ARM64.")
    helper = load_module("_hymalloc_diagnostic_builder", ROOT / "bench/diagnose-arm/build.py")
    fixed_helper = load_module("_hymalloc_fixed_bundle", ROOT / "bench/compare/prepare.py",
                               ROOT / "bench/compare")
    old = ROOT / "old"
    for source, identity in ((ROOT, CONFIG["current"]), (old, CONFIG["old"])):
        if helper.git(source, "rev-parse", "HEAD:src") != identity["src_tree"]:
            raise ValueError("allocator source differs from the pinned tree")
        if helper.version(source) != identity["version"]:
            raise ValueError("allocator version differs from the pinned tree")
        if source == old and helper.git(source, "rev-parse", "HEAD") != identity["commit"]:
            raise ValueError("old checkout differs from the pinned release")
        subprocess.run(["git", "-C", str(source), "diff", "--exit-code", "HEAD", "--",
                        "src", "Makefile"], check=True)
    if (helper.git(ROOT, "rev-parse", "HEAD:Makefile")
            != helper.git(ROOT, "rev-parse", CONFIG["current"]["commit"] + ":Makefile")):
        raise ValueError("current Makefile differs from the frozen ordinary build")
    source_commit = helper.git(ROOT, "rev-parse", "HEAD")
    if (helper.git(ROOT, "rev-parse", CONFIG["current"]["commit"] + ":src")
            != CONFIG["current"]["src_tree"]):
        raise ValueError("frozen current commit differs from the pinned source tree")
    original_bytes, fixed = fixed_helper.check_original(ROOT / "bundle")
    origin = CONFIG["fixed_bundle"]
    if (hashlib.sha256(original_bytes).hexdigest() != origin["manifests"][arch]
            or fixed["source_commit"] != origin["source_commit"]):
        raise ValueError("fixed native bundle differs from the screen plan")

    output = ROOT / "experiment"
    libraries, metadata, binaries = (output / name for name in ("lib", "metadata", "bin"))
    for directory in (libraries, metadata, binaries):
        directory.mkdir(parents=True, exist_ok=False)
    (metadata / "config.json").write_bytes(CONFIG_PATH.read_bytes())
    (metadata / "fixed-manifest.json").write_bytes(original_bytes)
    (metadata / "build.py").write_bytes(Path(__file__).read_bytes())
    for source, name in ((ROOT / "bench/diagnose-arm/build.py", "diagnostic-build.py"),
                         (ROOT / "bench/compare/prepare.py", "fixed-prepare.py"),
                         (ROOT / "bench/compare/contract.py", "fixed-contract.py"),
                         (ROOT / "bench/compare/baseline.json", "fixed-baseline.json")):
        (metadata / name).write_bytes(source.read_bytes())
    with (metadata / "tools.txt").open("w") as log:
        for argv in (["gcc", "--version"], ["g++", "--version"], ["make", "--version"],
                     ["objdump", "--version"], ["uname", "-a"]):
            subprocess.run(argv, stdout=log, stderr=subprocess.STDOUT, check=True)

    records = {}
    with tempfile.TemporaryDirectory(prefix="hymalloc-write-tail-",
                                     dir=os.environ["RUNNER_TEMP"]) as temporary:
        for name in FAMILIES:
            base = old if name == "old" else ROOT
            source = Path(temporary) / name
            source.mkdir()
            shutil.copy2(base / "Makefile", source / "Makefile")
            shutil.copytree(base / "src", source / "src")
            if name not in ("old", "current"):
                transform(helper, source, name)
            built = helper.record_sources(base, source, name, metadata)
            changed = built != helper.source_hashes(base)
            if changed != (name not in ("old", "current")):
                raise ValueError("unexpected candidate source difference")
            destination = libraries / (name + ".so")
            helper.build_library(source, name, destination, metadata)
            with (metadata / (name + ".asm")).open("w") as out:
                subprocess.run(["objdump", "-drwC", str(destination)], stdout=out, check=True)
            records[name] = {"path": str(destination.relative_to(ROOT)),
                             "version": helper.version(source),
                             "sha256": helper.sha256(destination),
                             "intervention": INTERVENTIONS[name]}

    generator = ROOT / "bench/diagnose-arm/make-split-calls.py"
    verifier = ROOT / "bench/diagnose-arm/verify.c"
    split_source = binaries / "split-calls.c"
    commands = [
        [sys.executable, str(generator), str(split_source), "--source",
         str(ROOT / "bench/programs/calls.c")],
        ["gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-fno-builtin", "-pthread",
         "-o", str(binaries / "split-calls"), str(split_source)],
        ["gcc", "-O2", "-Wall", "-Wextra", "-Werror", "-fPIC", "-shared",
         "-o", str(binaries / "verify.so"), str(verifier), "-ldl", "-pthread"],
    ]
    (metadata / "helper-commands.json").write_text(json.dumps(commands, indent=2) + "\n")
    with (metadata / "helpers-build.log").open("w") as log:
        for argv in commands:
            subprocess.run(argv, stdout=log, stderr=subprocess.STDOUT, check=True)
    with (metadata / "split-calls.asm").open("w") as out:
        subprocess.run(["objdump", "-drwC", str(binaries / "split-calls")],
                       stdout=out, check=True)
    for file, name in ((generator, "make-split-calls.py"), (verifier, "verify.c"),
                       (ROOT / "bench/programs/calls.c", "calls.original.c")):
        (metadata / name).write_bytes(file.read_bytes())

    manifest = {"schema": 1, "source_commit": source_commit,
                "current_commit": CONFIG["current"]["commit"],
                "src_tree": CONFIG["current"]["src_tree"],
                "old_commit": CONFIG["old"]["commit"], "architecture": arch,
                "libraries": records, "fixed_manifest": fixed, "sha256": {}}
    for filename, expected in fixed["sha256"].items():
        manifest["sha256"]["bundle/" + filename] = expected
    for file in sorted(output.rglob("*")):
        if file.is_file() and file != output / "manifest.json":
            manifest["sha256"][str(file.relative_to(ROOT))] = helper.sha256(file)
    (output / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
    print("Built five uninstrumented libraries, common verifier and separate split calls", flush=True)


if __name__ == "__main__":
    main()

# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Identities and raw evidence for the GitHub-only payload-write screen."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path, PurePosixPath
import re
import sys
import time

BENCH = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(BENCH / "compare"))
from contract import BASELINE, LOADERS, validate_usage
from run import (CALLS, OWN_TIME, capture, parse_calls, parse_reported, programs)

_spec = importlib.util.spec_from_file_location(
    "write_tail_split_contract", BENCH / "diagnose-arm/common.py")
_split = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(_split)

CURRENT_COMMIT = "3a51ff602eaba7f7cce2c70f0c8777978d090e04"
SOURCE_TREE = "9262a9773761689e1f516fc783a7a18c4f9532f4"
OLD_COMMIT = "87fe0f33a5e4e1695d383a54165e89d63d89d611"
FAMILIES = ("old", "current", "same", "read-hint", "l2-hint", "pack-read")
PROFILES = tuple(f"{name}-{b}" for name in FAMILIES for b in (10, 50))
CALL_NAMES = tuple(f"{mode}{n}" for mode, n in CALLS)
PROGRAM_NAMES = ("cfrac", "espresso", "larsonN", "alloc-test1",
                 "alloc-testN", "rptestN", "malloc-large")
PHASE_ROUNDS = {"calls": 12, "programs": 6, "split-calls": 6}
PHASE_TESTS = {"calls": CALL_NAMES, "programs": PROGRAM_NAMES,
               "split-calls": ("burst4",)}


def family(profile):
    name, budget = profile.rsplit("-", 1)
    if name not in FAMILIES or budget not in ("10", "50"):
        raise ValueError("unknown write-tail profile")
    return name, int(budget)


def validate_manifest(manifest):
    arch = manifest["architecture"]
    if (manifest["schema"] != 1 or arch not in LOADERS
            or manifest["current_commit"] != CURRENT_COMMIT
            or manifest["src_tree"] != SOURCE_TREE
            or manifest["old_commit"] != OLD_COMMIT
            or not re.fullmatch(r"[0-9a-f]{40}", manifest["source_commit"])):
        raise ValueError("wrong write-tail allocator identity")
    if set(manifest["libraries"]) != set(FAMILIES) - {"same"}:
        raise ValueError("incomplete intervention libraries")
    fixed = manifest["fixed_manifest"]
    from contract import validate_manifest as fixed_contract
    fixed_contract(fixed, frozen=True)
    hashes = manifest["sha256"]
    if (fixed["architecture"] != arch
            or hashes.get("experiment/metadata/fixed-manifest.json")
            != BASELINE["manifests"][arch]):
        raise ValueError("wrong frozen native bundle")
    for filename, digest in fixed["sha256"].items():
        if hashes.get("bundle/" + filename) != digest:
            raise ValueError("fixed file was changed: " + filename)
    for name, lib in manifest["libraries"].items():
        if (lib["path"] != f"experiment/lib/{name}.so"
                or lib["sha256"] != hashes.get(lib["path"])
                or lib["version"] != ("0.3.0" if name == "old" else "0.3.1-dev")
                or not lib["intervention"]):
            raise ValueError("wrong library identity: " + name)
    required = {"experiment/bin/verify.so", "experiment/bin/split-calls"}
    if not required.issubset(hashes):
        raise ValueError("missing sealed helpers")
    for name, digest in hashes.items():
        p = PurePosixPath(name)
        if (p.is_absolute() or ".." in p.parts or str(p) != name
                or not re.fullmatch(r"[0-9a-f]{64}", digest)):
            raise ValueError("invalid checksum entry")


def verify_files(root):
    manifest = json.loads((root / "experiment/manifest.json").read_text())
    validate_manifest(manifest)
    for name, expected in manifest["sha256"].items():
        if hashlib.sha256((root / name).read_bytes()).hexdigest() != expected:
            raise ValueError("checksum mismatch: " + name)
    original = (root / "experiment/metadata/fixed-manifest.json").read_bytes()
    if (hashlib.sha256(original).hexdigest()
            != BASELINE["manifests"][manifest["architecture"]]
            or json.loads(original) != manifest["fixed_manifest"]):
        raise ValueError("frozen original manifest differs")
    return manifest


def environment(root, manifest, profile):
    name, budget = family(profile)
    lib = manifest["libraries"]["current" if name == "same" else name]
    return {
        "PATH": os.defpath, "LANG": "C", "LC_ALL": "C",
        "LD_PRELOAD": str(root / "experiment/bin/verify.so") + ":" + str(root / lib["path"]),
        "GLIBC_TUNABLES": f"glibc.pthread.rseq=0:glibc.malloc.trim_overhead={budget}",
        "HYMALLOC_VERBOSE": "1", "BENCH_COUNTS": "1",
        "DIAG_PROFILE": profile, "DIAG_PROVIDER": str(root / lib["path"]),
        "DIAG_LIBC": str(root / "bundle/runtime/libc.so.6"), "DIAG_TRACED": "0",
    }


def verification(stderr, manifest, profile):
    name, budget = family(profile)
    lib = manifest["libraries"]["current" if name == "same" else name]
    if "DIAG_ERROR" in stderr or "ERROR: ld.so" in stderr:
        raise ValueError("provider or loader failure")
    startup = re.findall(r"^DIAG_VERIFY (.+)$", stderr, re.M)
    ended = re.findall(r"^DIAG_FINISH (.+)$", stderr, re.M)
    if len(startup) != 1 or len(ended) != 1:
        raise ValueError("missing or repeated runtime verification")
    fields = dict(token.split("=", 1) for token in startup[0].split())
    finish = dict(token.split("=", 1) for token in ended[0].split())
    if (fields != {"profile": profile, "libc": "2.44", "traced": "0"}
            or finish != {"profile": profile, "remaining_events": "0"}):
        raise ValueError("incorrect provider or completion identity")
    expected = (re.escape(lib["version"]) + r" by Hungyu Lin <dennylin0707@gmail\.com>, "
                r"https://github\.com/Denny-Lin/hymalloc: release budget "
                + re.escape(f"{budget / 10:.1f}") + r"%")
    banners = re.findall(r"^hymalloc (.+)$", stderr, re.M)
    if len(banners) != 1 or re.fullmatch(expected, banners[0]) is None:
        raise ValueError("wrong actual version or release budget")
    return fields


def command(root, folder, argv, test, manifest):
    fixed = manifest["fixed_manifest"]
    library_path = (str(root / "bundle/runtime") + ":" + str(root / "experiment/lib")
                    + ":" + fixed["system_library_path"])
    return [str(root / "bundle/bin/measure"), "/dev/null", str(folder / "stdout"),
            str(folder / "stderr"), str(root / "bundle" / fixed["loader"]),
            "--inhibit-cache", "--library-path", library_path, *argv]


def invoke(root, out, manifest, phase, test, profile, round_id, argv,
           timeout=600, override=None):
    raw = f"raw/{phase}/{round_id:02d}/{test}/{profile}"
    folder = out / raw
    folder.mkdir(parents=True, exist_ok=False)
    env = environment(root, manifest, profile)
    if override:
        env.update(override)
    arguments = command(root, folder, argv, test, manifest)
    row = {"phase": phase, "test": test, "profile": profile, "round": round_id,
           "raw": raw, "argv": arguments, "environment": env, "started_unix": time.time()}
    status, stdout, stderr = capture(arguments, env, timeout)
    row["launcher_status"] = status
    (folder / "launcher.stdout").write_text(stdout)
    (folder / "launcher.stderr").write_text(stderr)
    (folder / "invocation.json").write_text(json.dumps(row, indent=2) + "\n")
    if status != 0:
        raise ValueError(f"launcher failure {status}: {folder}")
    usage = json.loads(stdout)
    validate_usage(usage)
    row.update(usage)
    if usage["wait_status"] != 0 or stderr:
        raise ValueError(f"child failure {usage['wait_status']}: {folder}")
    row["verification"] = verification((folder / "stderr").read_text(), manifest, profile)
    return row, (folder / "stdout").read_text()


def task_argv(root, phase, test, seed):
    if phase in ("calls", "split-calls"):
        mode, n = {f"{m}{n}": (m, n) for m, n in CALLS}[test]
        binary = "bundle/bin/calls" if phase == "calls" else "experiment/bin/split-calls"
        return [str(root / binary), mode, str(n), str(seed)]
    if phase == "programs" and test in PROGRAM_NAMES:
        return programs(root / "bundle")[test]
    raise ValueError("unknown workload")


def parse_payload(phase, test, stdout):
    if phase == "calls":
        return parse_calls(stdout)
    if phase == "split-calls":
        return _split.parse_payload(phase, stdout, traced=False)
    if phase == "programs" and test in PROGRAM_NAMES:
        if test == "malloc-large" and stdout.strip():
            raise ValueError("unexpected output from original malloc-large")
        return {"reported_rate": parse_reported(test, stdout)} if test in OWN_TIME else None
    raise ValueError("unknown result payload")


def grid():
    return {(phase, r, test, profile)
            for phase, rounds in PHASE_ROUNDS.items()
            for r in range(1, rounds + 1) for test in PHASE_TESTS[phase]
            for profile in PROFILES}

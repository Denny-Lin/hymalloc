# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Required identities and fields shared by execution and offline reporting."""
import json
import math
from pathlib import Path, PurePosixPath
import re

VERSIONS = json.loads(Path(__file__).with_name("versions.json").read_text())
BASELINE = json.loads(Path(__file__).with_name("baseline.json").read_text())
USAGE_FIELDS = {"elapsed_s", "cpu_s", "max_rss_kb", "minor_faults", "wait_status"}
LOADERS = {"x86_64": "runtime/ld-linux-x86-64.so.2",
           "aarch64": "runtime/ld-linux-aarch64.so.1"}
BINARIES = ("cfrac", "espresso", "barnes", "larson", "larson-sized", "alloc-test",
            "xmalloc-test", "cache-scratch", "cache-thrash", "malloc-large",
            "mstress", "rptest", "calls", "measure", "stress", "check-calls")


def validate_usage(usage):
    if set(usage) != USAGE_FIELDS:
        raise ValueError("incomplete launcher usage fields")
    for field, value in usage.items():
        if not isinstance(value, (int, float)) or not math.isfinite(value) or value < 0:
            raise ValueError(f"invalid launcher field: {field}")
    if usage["elapsed_s"] <= 0 or usage["max_rss_kb"] <= 0:
        raise ValueError("empty launcher usage")


def validate_manifest(manifest, frozen=False):
    arch = manifest["architecture"]
    if manifest["schema"] != (1 if frozen else 2) or arch not in LOADERS:
        raise ValueError("unsupported bundle schema or architecture")
    if manifest["loader"] != LOADERS[arch] or manifest["versions"] != VERSIONS:
        raise ValueError("wrong fixed runtime or competitor versions")
    if not re.fullmatch("[0-9a-f]{40}", manifest["source_commit"]):
        raise ValueError("missing harness source identity")
    if frozen:
        if manifest["source_commit"] != BASELINE["source_commit"]:
            raise ValueError("unexpected frozen build commit")
    else:
        origin = {"run_id": BASELINE["run_id"],
                  "source_commit": BASELINE["source_commit"],
                  "manifest_sha256": BASELINE["manifests"][arch]}
        if manifest["fixed_origin"] != origin:
            raise ValueError("unexpected fixed competitor origin")
        if manifest["hymalloc"] != {**BASELINE["hymalloc"],
                                    "source_commit": manifest["source_commit"]}:
            raise ValueError("unexpected hymalloc source or version")
    multiarch = {"x86_64": "x86_64-linux-gnu", "aarch64": "aarch64-linux-gnu"}[arch]
    if manifest["system_library_path"] != f"/usr/lib/{multiarch}:/lib/{multiarch}":
        raise ValueError("unexpected system library search path")
    hashes = manifest["sha256"]
    required = {"runtime/libc.so.6", "runtime/libm.so.6", LOADERS[arch],
                "lib/verify.so", "lib/libgoogle_tcmalloc.so", "lib/libjemalloc.so",
                "lib/libmimalloc.so", "input/barnes", "input/largest.espresso",
                "metadata/versions.json", "metadata/config.log", "metadata/config.make",
                "metadata/build-tools.txt", "metadata/jemalloc-config.log",
                "metadata/mimalloc-CMakeCache.txt",
                "lib/google-build-metadata/settings.txt",
                "lib/google-build-metadata/MODULE.bazel.lock",
                "lib/google-build-metadata/compiler-actions.json"}
    required |= {"bin/" + name for name in BINARIES}
    if not frozen:
        required |= {"lib/libhymalloc.so", "metadata/fixed-manifest.json",
                     "metadata/hymalloc-build.log", "metadata/hymalloc-build-tools.txt",
                     "metadata/hymalloc-Makefile", "metadata/hymalloc.json"}
    if not isinstance(hashes, dict) or not required.issubset(hashes):
        raise ValueError("missing required executable, runtime or metadata hashes")
    for name, value in hashes.items():
        path = PurePosixPath(name)
        if path.is_absolute() or ".." in path.parts or str(path) != name:
            raise ValueError("invalid bundle hash path")
        if not re.fullmatch("[0-9a-f]{64}", value):
            raise ValueError("invalid bundle hash")
    if not frozen and hashes["metadata/fixed-manifest.json"] != BASELINE["manifests"][arch]:
        raise ValueError("wrong frozen manifest checksum")


def validate_fixed_files(manifest, original_bytes):
    """Check provenance independently of the new bundle's own hash table."""
    import hashlib
    expected = BASELINE["manifests"][manifest["architecture"]]
    if hashlib.sha256(original_bytes).hexdigest() != expected:
        raise ValueError("frozen manifest is not the approved baseline")
    original = json.loads(original_bytes)
    validate_manifest(original, frozen=True)
    if original["architecture"] != manifest["architecture"]:
        raise ValueError("frozen architecture differs")
    for name, value in original["sha256"].items():
        # Only the common startup verifier is rebuilt to accept hymalloc.
        # Competitor DSOs, benchmark binaries, input and runtime stay exact.
        if name != "lib/verify.so" and manifest["sha256"].get(name) != value:
            raise ValueError(f"fixed competitor file changed: {name}")


def validate_machine(machine, manifest):
    required = {"vm", "architecture", "uname", "lscpu", "meminfo", "thp",
                "image_os", "image_version", "run_id"}
    if not required.issubset(machine):
        raise ValueError("incomplete machine metadata")
    if machine["architecture"] != manifest["architecture"]:
        raise ValueError("machine and bundle architecture differ")
    if machine["vm"] not in range(1, 6) or not str(machine["run_id"]).isdigit():
        raise ValueError("invalid VM identity")
    if machine["uname"]["machine"] != machine["architecture"] or not machine["uname"]["release"]:
        raise ValueError("incomplete kernel metadata")
    if not machine["lscpu"].get("lscpu") or "MemTotal:" not in machine["meminfo"]:
        raise ValueError("missing CPU or memory metadata")
    if "[madvise]" not in machine["thp"]:
        raise ValueError("unexpected THP policy")
    if not machine["image_os"] or not machine["image_version"]:
        raise ValueError("missing runner image identity")

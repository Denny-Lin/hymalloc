# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""GitHub-only reuse of the approved competitors with the current hymalloc."""
import argparse
import hashlib
import json
from pathlib import Path
import platform
import re
import subprocess

from contract import BASELINE, validate_fixed_files, validate_manifest


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_original(bundle):
    raw = (bundle / "manifest.json").read_bytes()
    if hashlib.sha256(raw).hexdigest() != BASELINE["manifests"][platform.machine()]:
        raise ValueError("wrong original competitor bundle")
    original = json.loads(raw)
    validate_manifest(original, frozen=True)
    if original["architecture"] != platform.machine():
        raise ValueError("wrong native bundle architecture")
    for name, value in original["sha256"].items():
        if digest(bundle / name) != value:
            raise ValueError(f"original bundle hash mismatch: {name}")
    return raw, original


def seal(bundle):
    original_bytes = (bundle / "metadata/fixed-manifest.json").read_bytes()
    original = json.loads(original_bytes)
    source_commit = subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip()
    source_tree = subprocess.check_output(["git", "rev-parse", "HEAD:src"], text=True).strip()
    subprocess.run(["git", "diff", "--exit-code", "HEAD", "--", "src", "Makefile"], check=True)
    version = re.search(r'^#define HYMALLOC_VERSION "([^"]+)"$',
                        Path("src/version.h").read_text(), re.M).group(1)
    if {"version": version, "source_tree": source_tree} != BASELINE["hymalloc"]:
        raise ValueError("candidate source differs from the planned comparison")
    identity = {"version": version, "source_tree": source_tree, "source_commit": source_commit}
    (bundle / "metadata/hymalloc.json").write_text(json.dumps(identity, indent=2) + "\n")
    manifest = {**original, "schema": 2, "source_commit": source_commit,
                "hymalloc": identity,
                "fixed_origin": {"run_id": BASELINE["run_id"],
                                 "source_commit": BASELINE["source_commit"],
                                 "manifest_sha256": BASELINE["manifests"][platform.machine()]},
                "sha256": {}}
    for path in sorted(bundle.rglob("*")):
        if path.is_file() and path != bundle / "manifest.json":
            manifest["sha256"][str(path.relative_to(bundle))] = digest(path)
    validate_manifest(manifest)
    validate_fixed_files(manifest, original_bytes)
    (bundle / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mode", choices=("original", "seal"))
    parser.add_argument("bundle", type=Path)
    args = parser.parse_args()
    if args.mode == "original":
        raw, _ = check_original(args.bundle)
        (args.bundle / "metadata/fixed-manifest.json").write_bytes(raw)
    else:
        seal(args.bundle)


if __name__ == "__main__":
    main()

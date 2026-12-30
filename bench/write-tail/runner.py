# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Balanced same-machine payload-write experiments, only in GitHub Actions."""
import argparse
import json
import os
from pathlib import Path
import platform
import random

from common import (CALL_NAMES, PHASE_ROUNDS, PHASE_TESTS, PROFILES, PROGRAM_NAMES,
                    invoke, parse_payload, task_argv, verify_files)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--seed", required=True, type=int)
    args = parser.parse_args()
    if os.environ.get("GITHUB_ACTIONS") != "true":
        parser.error("Run this experiment only in GitHub Actions")
    root, out = Path.cwd().resolve(), args.output.resolve()
    manifest = verify_files(root)
    if platform.machine() != manifest["architecture"]:
        raise ValueError("the native bundle does not match this machine")
    out.mkdir(parents=True, exist_ok=True)
    if (out / "results.jsonl").exists():
        raise ValueError("previous results already exist")
    plan = {"schema": 1, "phase_rounds": PHASE_ROUNDS, "seed": args.seed,
            "root": str(root), "out": str(out), "profiles": list(PROFILES),
            "calls": list(CALL_NAMES), "programs": list(PROGRAM_NAMES)}
    (out / "plan.json").write_text(json.dumps(plan, indent=2) + "\n")
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    (out / "fixed-manifest.json").write_bytes(
        (root / "experiment/metadata/fixed-manifest.json").read_bytes())
    rng = random.Random(args.seed)
    orders = {}
    with (out / "results.jsonl").open("x") as output:
        for phase, rounds in PHASE_ROUNDS.items():
            for r in range(1, rounds + 1):
                for test in PHASE_TESTS[phase]:
                    key = phase, test
                    orders[key] = (rng.sample(list(PROFILES), len(PROFILES))
                                   if r % 2 else orders[key][::-1])
                    for position, profile in enumerate(orders[key]):
                        row, stdout = invoke(
                            root, out, manifest, phase, test, profile, r,
                            task_argv(root, phase, test, args.seed * 1000 + r))
                        row["position"] = position
                        row["result"] = parse_payload(phase, test, stdout)
                        output.write(json.dumps(row, sort_keys=True) + "\n")
                        output.flush()
                print(f"{phase} round {r}/{rounds} complete", flush=True)
    (out / "complete.json").write_text('{"schema":1,"complete":true}\n')


if __name__ == "__main__":
    main()

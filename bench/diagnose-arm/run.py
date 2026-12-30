# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Twelve paired rounds on each native GitHub ARM VM, without local tests."""
import argparse
import json
import os
from pathlib import Path
import random

from common import (CALL_NAMES, PROFILES, TRACE_PROFILES, family, invoke,
                    parse_payload, task_argv, verify_files)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--rounds", type=int, default=12)
    parser.add_argument("--seed", type=int, required=True)
    args = parser.parse_args()
    if os.environ.get("GITHUB_ACTIONS") != "true":
        parser.error("Run only on GitHub")
    if args.rounds != 12:
        parser.error("The declared diagnostic plan requires twelve rounds")
    root, out = Path.cwd().resolve(), args.output.resolve()
    manifest = verify_files(root)
    out.mkdir(parents=True, exist_ok=True)
    if (out / "results.jsonl").exists():
        raise ValueError("previous results already exist")
    plan = {"schema": 1, "rounds": args.rounds, "seed": args.seed,
            "root": str(root), "out": str(out), "profiles": list(PROFILES),
            "trace_profiles": list(TRACE_PROFILES), "calls": list(CALL_NAMES)}
    (out / "plan.json").write_text(json.dumps(plan, indent=2) + "\n")
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    (out / "fixed-manifest.json").write_bytes((root / "diagnosis/metadata/fixed-manifest.json").read_bytes())
    order = {}
    rng = random.Random(args.seed)
    with (out / "results.jsonl").open("x") as f:
        for phase, tests, profiles in (
                ("calls", CALL_NAMES, PROFILES), ("programs", ("malloc-large",), PROFILES),
                ("split-calls", CALL_NAMES, TRACE_PROFILES),
                ("split-large", ("malloc-large",), TRACE_PROFILES)):
            for r in range(1, args.rounds + 1):
                for test in tests:
                    key = phase, test
                    order[key] = rng.sample(list(profiles), len(profiles)) if r % 2 else order[key][::-1]
                    for position, profile in enumerate(order[key]):
                        argv = task_argv(root, phase, test, args.seed * 1000 + r)
                        row, stdout = invoke(root, out, manifest, phase, test, profile, r, argv)
                        row["position"] = position
                        row["result"] = parse_payload(phase, stdout, family(profile)[0] == "trace")
                        f.write(json.dumps(row, sort_keys=True) + "\n")
                        f.flush()
                print(f"{phase} round {r}/{args.rounds} complete", flush=True)
    (out / "complete.json").write_text('{"schema":1,"complete":true}\n')


if __name__ == "__main__":
    main()

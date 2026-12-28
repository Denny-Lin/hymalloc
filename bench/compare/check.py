# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""GitHub-only validation of the real verifier, runner and result checker."""
import copy
import json
from pathlib import Path
import sys

from run import (CALLS, OWN_TIME, PROFILES, command_line, environment, invoke, parse_calls,
                 parse_verification, programs, verify_bundle)
from run import validate_planned_invocation
from report import validate_grid
from contract import validate_manifest, validate_usage


def must_fail(function, message):
    try:
        function()
    except (ValueError, KeyError, TypeError):
        print("PASS negative:", message, flush=True)
    else:
        raise AssertionError("missed invalid input: " + message)


def main():
    bundle, out = map(lambda x: Path(x).resolve(), sys.argv[1:3])
    out.mkdir(parents=True, exist_ok=True)
    manifest = verify_bundle(bundle)
    first = None
    for profile in PROFILES:
        # /bin/true does not promise to allocate. The actual startup verifier
        # must force initialization and verify this exact tested process.
        record, _ = invoke(bundle, out, manifest, profile, ["/bin/true"],
                           "check", "true", 0, timeout=30)
        if first is None:
            first = record
        record, text = invoke(bundle, out, manifest, profile,
                              [str(bundle / "bin/stress")],
                              "check", "stress", 0, timeout=120)
        if text.strip() != "allocator stress passed":
            raise AssertionError(profile + ": missing stress completion")
        record, text = invoke(bundle, out, manifest, profile,
                              [str(bundle / "bin/calls"), "tiny", "1", "17"],
                              "check", "calls", 0, timeout=30)
        parsed = parse_calls(text)
        if parsed["malloc_count"] != parsed["free_count"]:
            raise AssertionError("replacement call counts differ")
        print("PASS provider, content and counters:", profile, flush=True)

    def wrong_provider():
        invoke(bundle, out, manifest, "glibc", ["/bin/true"],
               "negative", "provider", 0, timeout=30,
               override={"BENCH_PROVIDER": str(bundle / "lib/libmimalloc.so")})
    must_fail(wrong_provider, "wrong provider exits before main")
    raw = out / "raw/negative/00/provider/glibc"
    usage = json.loads((raw / "launcher.stdout").read_text())
    if usage["wait_status"] != 117 * 256:
        raise AssertionError("wrong-provider failure was not the intended exit")
    if "BENCH_VERIFY_ERROR provider mismatch: malloc\n" not in (raw / "stderr").read_text():
        raise AssertionError("wrong-provider diagnostic was not the intended one")

    def absent_allocator():
        invoke(bundle, out, manifest, "google", ["/bin/true"],
               "negative", "absent", 0, timeout=30,
               override={"LD_PRELOAD": str(bundle / "lib/verify.so")})
    must_fail(absent_allocator, "no silent fallback to system malloc")
    raw = out / "raw/negative/00/absent/google"
    usage = json.loads((raw / "launcher.stdout").read_text())
    if usage["wait_status"] != 117 * 256:
        raise AssertionError("missing-provider failure was not the intended exit")
    if "BENCH_VERIFY_ERROR provider mismatch: malloc\n" not in (raw / "stderr").read_text():
        raise AssertionError("missing-provider diagnostic was not the intended one")

    must_fail(lambda: parse_calls("{}"), "success banner without benchmark result")
    must_fail(lambda: parse_verification("BENCH_VERIFY profile=glibc libc=2.44\n", "glibc"),
              "missing normal completion")
    must_fail(lambda: parse_calls(json.dumps({
        "allocation_rate": 9, "elapsed_s": 1, "malloc_count": 1000,
        "free_count": 1000, "malloc_ns": [1, 2, 3], "free_ns": [1, 2, 3]})),
        "inconsistent count and throughput")

    # The full-grid checker must reject a missing run and an entire missing
    # profile, even when every remaining result is individually successful.
    plan = {"profiles": list(PROFILES), "programs": list(programs(bundle)),
            "calls": [f"{mode}{n}" for mode, n in CALLS], "rounds": 2}
    rows = []
    for phase, tests, rounds in (
        ("warmup", ["cfrac", "espresso", "barnes"], [0]),
        ("programs", plan["programs"], [1, 2]),
        ("calls", plan["calls"], [1, 2])):
        for r in rounds:
            for test in tests:
                for position, profile in enumerate(PROFILES):
                    row = copy.deepcopy(first)
                    row.update(phase=phase, test=test, round=r, profile=profile)
                    row["verification"]["profile"] = profile
                    row["position"] = position if r != 2 else len(PROFILES) - position - 1
                    row["calls"] = {"allocation_rate": 1000, "elapsed_s": 1,
                                    "malloc_count": 1000, "free_count": 1000,
                                    "malloc_ns": [10, 20, 30], "free_ns": [10, 20, 30]}
                    if phase == "programs" and test in OWN_TIME:
                        row["reported_value"] = 1.0
                    rows.append(row)
    validate_grid(rows, plan)
    must_fail(lambda: validate_grid(rows[:-1], plan), "one missing planned run")
    must_fail(lambda: validate_grid([r for r in rows if r["profile"] != "mimalloc"], plan),
              "whole missing profile")
    must_fail(lambda: validate_grid(rows + rows[-1:], plan), "duplicate result")
    changed = copy.deepcopy(rows)
    for row in changed:
        if row["phase"] == "calls" and row["round"] == 2:
            row["position"] = len(PROFILES) - row["position"] - 1
    must_fail(lambda: validate_grid(changed, plan), "unbalanced random/reverse pair")
    changed = copy.deepcopy(rows)
    for row in changed:
        if row["phase"] == "programs" and row["test"] in OWN_TIME:
            del row["reported_value"]
            break
    must_fail(lambda: validate_grid(changed, plan), "missing timed-program throughput result")
    must_fail(lambda: validate_usage({}), "empty launcher usage")
    changed_manifest = copy.deepcopy(manifest)
    changed_manifest["sha256"] = {}
    must_fail(lambda: validate_manifest(changed_manifest), "empty bundle hashes")
    changed_manifest = copy.deepcopy(manifest)
    del changed_manifest["sha256"]["lib/libgoogle_tcmalloc.so"]
    must_fail(lambda: validate_manifest(changed_manifest), "missing competitor identity")
    planned = {"seed": 9101, "bundle_root": str(bundle), "out_root": str(out)}
    invocation = {
        "phase": "programs", "round": 1, "test": "cache-scratchN",
        "profile": "glibc", "raw": "raw/programs/01/cache-scratchN/glibc",
        "environment": environment(bundle, "glibc"),
    }
    invocation["argv"] = command_line(bundle, manifest, out / invocation["raw"],
                                      programs(bundle)["cache-scratchN"], "cache-scratchN")
    validate_planned_invocation(invocation, planned, manifest)
    changed_invocation = copy.deepcopy(invocation)
    # Keep both metadata copies internally consistent, but change the actual
    # workload from four workers to one. The plan must still reject it.
    command = programs(bundle)["cache-scratchN"].copy()
    command[1] = "1"
    changed_invocation["argv"] = command_line(bundle, manifest, out / invocation["raw"],
                                             command, "cache-scratchN")
    must_fail(lambda: validate_planned_invocation(changed_invocation, planned, manifest),
              "consistent metadata for the wrong workload")
    print("all comparison checks passed", flush=True)


if __name__ == "__main__":
    main()

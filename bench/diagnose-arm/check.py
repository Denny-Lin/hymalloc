# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""GitHub-only content, negative-control and reporting checks before timing."""
import copy
import json
import math
import os
from pathlib import Path
import re
import sys

from common import (CALL_NAMES, PROFILES, TRACE_PROFILES, family, invoke,
                    parse_payload, verify_files)
from results import call_getter, markdown, paired, report, validate_grid


def must_fail(function, reason):
    try:
        function()
    except (ValueError, KeyError, TypeError):
        print("PASS negative:", reason, flush=True)
    else:
        raise AssertionError("invalid input accepted: " + reason)


def main():
    if os.environ.get("GITHUB_ACTIONS") != "true":
        raise SystemExit("Run checks only on GitHub")
    root, out = Path.cwd().resolve(), Path(sys.argv[1]).resolve()
    manifest = verify_files(root)
    samples = {}
    for profile in (*PROFILES, "trace-10", "trace-50"):
        invoke(root, out, manifest, "check", "true", profile, 0, ["/bin/true"], timeout=30)
        _, stdout = invoke(root, out, manifest, "check", "stress", profile, 0,
                           [str(root / "bundle/bin/stress")], timeout=120)
        if stdout.strip() != "allocator stress passed":
            raise ValueError("missing content-check completion")
        row, stdout = invoke(root, out, manifest, "check", "calls", profile, 0,
                             [str(root / "bundle/bin/calls"), "burst", "4", "17"])
        row["result"] = parse_payload("calls", stdout)
        samples["calls", profile] = row
        print("PASS provider, budget, allocation content and original calls:", profile, flush=True)
    for profile in TRACE_PROFILES:
        traced = family(profile)[0] == "trace"
        row, stdout = invoke(root, out, manifest, "check", "split-calls", profile, 0,
                             [str(root / "diagnosis/bin/split-calls"), "burst", "4", "17"])
        row["result"] = parse_payload("split-calls", stdout, traced)
        samples["split-calls", profile] = row
        row, stdout = invoke(root, out, manifest, "check", "split-large", profile, 0,
                             [str(root / "diagnosis/bin/split-large"), "17", "32"])
        row["result"] = parse_payload("split-large", stdout, traced, iterations=32, seed=17)
        samples["split-large", profile] = row
    for profile in ("trace-10", "trace-50"):
        row, stdout = invoke(root, out, manifest, "check", "original-large", profile, 0,
                             [str(root / "bundle/bin/malloc-large")])
        parse_payload("programs", stdout)
        stderr = (out / row["raw"] / "stderr").read_text()
        events = int(re.search(r"remaining_events=(\d+)", stderr).group(1))
        if events & ((1 << 12) | (1 << 16)) == 0:
            raise ValueError("original large program did not visit a large allocation path")
        samples["programs", profile] = row
    for case, override in (
            ("provider", {"DIAG_PROVIDER": str(root / "diagnosis/lib/old.so")}),
            ("absent", {"LD_PRELOAD": str(root / "diagnosis/bin/verify.so")})):
        must_fail(lambda: invoke(root, out, manifest, "negative", case, "current-10", 0,
                                ["/bin/true"], override=override), "wrong or missing provider")
        raw = out / f"raw/negative/00/{case}/current-10"
        usage = json.loads((raw / "launcher.stdout").read_text())
        if (usage["wait_status"] != 117 * 256
                or "DIAG_ERROR provider mismatch: malloc\n" not in (raw / "stderr").read_text()):
            raise ValueError("provider negative control failed for an unrelated reason")
    must_fail(lambda: invoke(root, out, manifest, "negative", "budget", "current-10", 0,
                            ["/bin/true"], override={"GLIBC_TUNABLES":
                            "glibc.pthread.rseq=0:glibc.malloc.trim_overhead=50"}), "mislabeled budget")
    raw = out / "raw/negative/00/budget/current-10"
    if json.loads((raw / "launcher.stdout").read_text())["wait_status"] != 0:
        raise ValueError("wrong-budget control did not exit normally")
    from common import verification
    opposite = (raw / "stderr").read_text().replace("profile=current-10", "profile=current-50")
    verification(opposite, manifest, "current-50")

    plan = {"rounds": 12, "profiles": list(PROFILES), "trace_profiles": list(TRACE_PROFILES),
            "calls": list(CALL_NAMES), "seed": 1}
    rows = []
    for phase, tests, profiles in (
            ("calls", CALL_NAMES, PROFILES), ("programs", ("malloc-large",), PROFILES),
            ("split-calls", CALL_NAMES, TRACE_PROFILES), ("split-large", ("malloc-large",), TRACE_PROFILES)):
        for r in range(1, 13):
            for test in tests:
                for position, profile in enumerate(profiles):
                    source = samples.get((phase, profile), samples["calls", "current-10"])
                    if phase == "programs":
                        source = samples["programs", "trace-10"]
                    row = copy.deepcopy(source)
                    row.update(phase=phase, test=test, profile=profile, round=r,
                               position=position if r % 2 else len(profiles) - position - 1)
                    rows.append(row)
    index = validate_grid(rows, plan)
    must_fail(lambda: validate_grid(rows[:-1], plan), "missing one planned result")
    must_fail(lambda: validate_grid([r for r in rows if r["profile"] != "line-hold-10"], plan),
              "missing one whole intervention")
    must_fail(lambda: validate_grid(rows + rows[-1:], plan), "duplicate result")
    changed = copy.deepcopy(rows)
    changed[0]["position"] = 1
    must_fail(lambda: validate_grid(changed, plan), "wrong balanced order")
    payload = copy.deepcopy(samples["split-calls", "current-10"]["result"])
    payload["alloc_only_count"] += 1
    must_fail(lambda: parse_payload("split-calls", json.dumps(payload)), "incorrect split call counts")
    payload = copy.deepcopy(samples["split-large", "current-10"]["result"])
    payload["phase_ns"] += 1
    must_fail(lambda: parse_payload("split-large", json.dumps(payload), iterations=32, seed=17),
              "incorrect split-large time partition")
    from common import validate_manifest
    changed_manifest = copy.deepcopy(manifest)
    changed_manifest["events"].reverse()
    must_fail(lambda: validate_manifest(changed_manifest), "incorrect event-bit labels")
    tiny = {"result": {"malloc_count": 9999, "malloc_ns": [1, 2, 3]}}
    if call_getter("malloc_p999")(tiny) is not None:
        raise AssertionError("unsupported tail accepted")
    tiny = {"result": {"alloc_only_count": 9999, "alloc_only_ns": [1, 2, 3]}}
    if call_getter("alloc_only_p999")(tiny) is not None:
        raise AssertionError("unsupported diagnostic tail accepted")
    hosts = []
    for mode in ("madvise", "always"):
        for vm in range(1, 6):
            hosts.append({"plan": {**plan, "seed": vm}, "manifest": manifest, "index": index,
                          "machine": {"mode": mode, "vm": vm, "run_id": "1"}})
    # Exercise the complete rendering path before spending time on formal rounds.
    synthetic = report(hosts)
    if "ARM diagnosis against v0.3.0" not in markdown(synthetic):
        raise AssertionError("report did not render")
    z = paired(hosts[:5], "programs", "malloc-large", "old-10", "old-10", lambda r: r["elapsed_s"])
    if not z["available"] or not math.isclose(z["ratio"], 1):
        raise AssertionError("self-reference ratio is not one")
    print("All provider, content, diagnostic and report checks passed", flush=True)


if __name__ == "__main__":
    main()

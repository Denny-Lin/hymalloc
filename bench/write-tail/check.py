# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""GitHub-only provider/content checks and negative reporting controls."""
import copy
import json
import math
import os
from pathlib import Path
import shutil
import sys

from common import (CALL_NAMES, PHASE_ROUNDS, PROGRAM_NAMES, PROFILES, command,
                    environment, invoke, parse_payload, task_argv,
                    validate_manifest, verification, verify_files)
from results import (TESTS, call_getter, decision, markdown, paired, program_cost,
                     report, validate_grid, validate_invocation, validate_raw)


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
    for profile in PROFILES:
        invoke(root, out, manifest, "check", "true", profile, 0, ["/bin/true"], timeout=30)
        _, stdout = invoke(root, out, manifest, "check", "stress", profile, 0,
                           [str(root / "bundle/bin/stress")], timeout=120)
        if stdout.strip() != "allocator stress passed":
            raise ValueError("missing allocation/content-check completion")
        for phase in ("calls", "split-calls"):
            row, stdout = invoke(root, out, manifest, phase, "burst4", profile, 0,
                                 task_argv(root, phase, "burst4", 17))
            row["result"] = parse_payload(phase, "burst4", stdout)
            samples[phase, profile] = row
        print("PASS provider, budget, content and call diagnostics:", profile, flush=True)
    for test in PROGRAM_NAMES:
        row, stdout = invoke(root, out, manifest, "check", test, "current-10", 0,
                             task_argv(root, "programs", test, 17))
        row["result"] = parse_payload("programs", test, stdout)
        samples["programs", test] = row

    # Exercise the exact raw-record validator with real successful process output.
    sample = samples["calls", "current-10"]
    original = out / sample["raw"]
    validate_raw(sample, original, manifest)
    fixture = out / "raw-validation-fixture"
    shutil.copytree(original, fixture)
    (fixture / "stdout").write_text("")
    must_fail(lambda: validate_raw(sample, fixture, manifest), "raw payload missing despite successful provider")
    shutil.copyfile(original / "stdout", fixture / "stdout")
    changed_sample = copy.deepcopy(sample)
    changed_sample["max_rss_kb"] += 1
    must_fail(lambda: validate_raw(changed_sample, fixture, manifest), "recorded resources differ from raw launcher")
    (fixture / "stderr").write_text((original / "stderr").read_text().replace("DIAG_FINISH", "BROKEN_FINISH"))
    must_fail(lambda: validate_raw(sample, fixture, manifest), "raw completion banner missing")
    shutil.copyfile(original / "stderr", fixture / "stderr")
    (fixture / "launcher.stdout").unlink()
    must_fail(lambda: validate_raw(sample, fixture, manifest), "missing raw launcher output")

    for case, override in (
            ("provider", {"DIAG_PROVIDER": str(root / "experiment/lib/old.so")}),
            ("absent", {"LD_PRELOAD": str(root / "experiment/bin/verify.so")})):
        must_fail(lambda: invoke(root, out, manifest, "negative", case, "current-10", 0,
                                ["/bin/true"], override=override), "wrong or absent allocation provider")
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
    opposite = (raw / "stderr").read_text().replace("profile=current-10", "profile=current-50")
    verification(opposite, manifest, "current-50")
    old_lib = root / manifest["libraries"]["old"]["path"]
    must_fail(lambda: invoke(root, out, manifest, "negative", "version", "current-10", 0,
                            ["/bin/true"], override={
                                "LD_PRELOAD": str(root / "experiment/bin/verify.so") + ":" + str(old_lib),
                                "DIAG_PROVIDER": str(old_lib)}), "mislabeled actual allocator version")
    raw = out / "raw/negative/00/version/current-10"
    if json.loads((raw / "launcher.stdout").read_text())["wait_status"] != 0:
        raise ValueError("wrong-version control did not exit normally")
    verification((raw / "stderr").read_text().replace("profile=current-10", "profile=old-10"), manifest, "old-10")

    plan = {"schema": 1, "phase_rounds": PHASE_ROUNDS, "profiles": list(PROFILES),
            "calls": list(CALL_NAMES), "programs": list(PROGRAM_NAMES), "seed": 1,
            "root": str(root), "out": str(out)}
    rows = []
    for phase, tests in TESTS.items():
        for r in range(1, PHASE_ROUNDS[phase] + 1):
            for test in tests:
                for position, profile in enumerate(PROFILES):
                    source = (samples["programs", test] if phase == "programs"
                              else samples[phase, profile])
                    row = copy.deepcopy(source)
                    raw = f"raw/{phase}/{r:02d}/{test}/{profile}"
                    row.update(phase=phase, test=test, profile=profile, round=r, raw=raw,
                               position=position if r % 2 else len(PROFILES) - position - 1,
                               argv=command(root, out / raw,
                                            task_argv(root, phase, test, 1000 + r), test, manifest),
                               environment=environment(root, manifest, profile))
                    rows.append(row)
    index = validate_grid(rows, plan)
    for row in rows:
        validate_invocation(row, plan, manifest)
    must_fail(lambda: validate_grid(rows[:-1], plan), "missing one planned result")
    must_fail(lambda: validate_grid([r for r in rows if r["profile"] != "pack-read-10"], plan),
              "missing one whole intervention")
    must_fail(lambda: validate_grid(rows + rows[-1:], plan), "duplicate result")
    changed = copy.deepcopy(rows)
    changed[0]["position"] = 1
    must_fail(lambda: validate_grid(changed, plan), "incorrect random/reverse balance")
    changed = copy.deepcopy(rows)
    changed[0]["wait_status"] = 256
    must_fail(lambda: validate_grid(changed, plan), "nonzero child exit status")
    changed_row = copy.deepcopy(rows[0])
    changed_row["argv"][-1] = "99999"
    must_fail(lambda: validate_invocation(changed_row, plan, manifest), "wrong per-round seed")
    changed_row = copy.deepcopy(rows[0])
    changed_row["environment"]["GLIBC_TUNABLES"] += ":glibc.malloc.tcache_count=0"
    must_fail(lambda: validate_invocation(changed_row, plan, manifest), "unfair extra tunable")
    changed_manifest = copy.deepcopy(manifest)
    changed_manifest["src_tree"] = "0" * 40
    must_fail(lambda: validate_manifest(changed_manifest), "different product source")
    changed_manifest = copy.deepcopy(manifest)
    changed_manifest["libraries"]["read-hint"]["sha256"] = "0" * 64
    must_fail(lambda: validate_manifest(changed_manifest), "unsealed intervention identity")
    must_fail(lambda: parse_payload("calls", "burst4", ""), "provider banner without measured calls")
    must_fail(lambda: parse_payload("programs", "larsonN", ""), "missing application rate")
    must_fail(lambda: parse_payload("programs", "malloc-large", "unexpected"), "changed original program output")
    payload = copy.deepcopy(samples["split-calls", "current-10"]["result"])
    payload["alloc_only_count"] += 1
    must_fail(lambda: parse_payload("split-calls", "burst4", json.dumps(payload)), "wrong split call count")
    payload = copy.deepcopy(samples["split-calls", "current-10"]["result"])
    payload["phase_ns"]["writes"] += 1
    must_fail(lambda: parse_payload("split-calls", "burst4", json.dumps(payload)), "wrong split time partition")
    payload = copy.deepcopy(samples["split-calls", "current-10"]["result"])
    payload["event_getter"] = True
    must_fail(lambda: parse_payload("split-calls", "burst4", json.dumps(payload)), "unexpected tracing in a timed library")
    for stem, count in (("malloc", "malloc_count"), ("free", "free_count"),
                        ("alloc_only", "alloc_only_count"), ("write_only", "write_only_count")):
        for label, _, minimum in (("p99", 0, 1000), ("p999", 1, 10000), ("p9999", 2, 100000)):
            tiny = {"result": {count: minimum - 1, stem + "_ns": [1, 2, 3]}}
            if call_getter(stem + "_" + label)(tiny) is not None:
                raise AssertionError("unsupported tail accepted")

    hosts = []
    for architecture in ("aarch64", "x86_64"):
        synthetic_manifest = copy.deepcopy(manifest)
        synthetic_manifest["architecture"] = architecture
        for vm in range(1, 4):
            hosts.append({"plan": {**plan, "seed": vm}, "manifest": synthetic_manifest,
                          "index": index, "machine": {"architecture": architecture, "vm": vm, "run_id": "1"}})
    rendered = report(hosts)
    if "Small-allocation write-tail experiment" not in markdown(rendered):
        raise AssertionError("full report did not render")
    z = paired(hosts[:3], "calls", "burst4", "current-10", "current-10", call_getter("allocation_rate"))
    if not z["available"] or not math.isclose(z["ratio"], 1):
        raise AssertionError("self-reference ratio is not one")
    for higher in (False, True):
        above = {"available": True, "ratio": 2, "ci95": [1.5, 2.5]}
        below = {"available": True, "ratio": .5, "ci95": [.4, .6]}
        if (decision(above, higher) != ("improvement" if higher else "regression")
                or decision(below, higher) != ("regression" if higher else "improvement")
                or decision({"available": True, "ci95": [.9, 1.1]}, higher) != "inconclusive"):
            raise AssertionError("wrong interval decision direction")
    if program_cost({"result": {"reported_rate": 4}, "elapsed_s": 99}) != .25:
        raise AssertionError("reported program rate was not inverted")
    # A distinct selected reference must be used, including programs with their own rates.
    artificial = copy.deepcopy(hosts[:3])
    for host in artificial:
        for r in range(1, PHASE_ROUNDS["programs"] + 1):
            for profile, rate in (("old-10", 2), ("current-10", 4), ("read-hint-10", 8)):
                host["index"]["programs", r, "larsonN", profile]["result"] = {"reported_rate": rate}
    a = paired(artificial, "programs", "larsonN", "read-hint-10", "current-10", program_cost)
    b = paired(artificial, "programs", "larsonN", "read-hint-10", "old-10", program_cost)
    if not math.isclose(a["ratio"], .5) or not math.isclose(b["ratio"], .25):
        raise AssertionError("selected references or program-cost direction changed")
    must_fail(lambda: report(hosts[:-1]), "missing one architecture VM")
    changed = copy.deepcopy(hosts)
    changed[-1]["machine"]["vm"] = 1
    must_fail(lambda: report(changed), "duplicate VM artifact")
    changed = copy.deepcopy(hosts)
    changed[-1]["machine"]["run_id"] = "2"
    must_fail(lambda: report(changed), "mixed workflow runs")
    print("All provider, content, fairness and report checks passed", flush=True)


if __name__ == "__main__":
    main()

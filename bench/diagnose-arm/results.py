# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Validate the complete ten-VM diagnostic grid and report paired effects."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import statistics

from common import (CALL_NAMES, EVENT_NAMES, FAMILIES, PROFILES, TRACE_PROFILES, command,
                    environment, family, grid, parse_payload, task_argv,
                    validate_manifest, validate_usage, verification)

QUANTILES = (("p99", 0, 1000), ("p999", 1, 10000), ("p9999", 2, 100000))


def validate_grid(rows, plan):
    if (plan["rounds"] != 12 or plan["profiles"] != list(PROFILES)
            or plan["trace_profiles"] != list(TRACE_PROFILES)
            or plan["calls"] != list(CALL_NAMES)):
        raise ValueError("unexpected diagnostic plan")
    expected = grid(plan["rounds"])
    index = {}
    for row in rows:
        key = row["phase"], row["round"], row["test"], row["profile"]
        if key not in expected or key in index:
            raise ValueError("unexpected or duplicate result")
        if row["launcher_status"] != 0 or row["wait_status"] != 0:
            raise ValueError("failed diagnostic result")
        index[key] = row
    if set(index) != expected:
        raise ValueError("incomplete diagnostic grid")
    for phase, tests, profiles in (
            ("calls", CALL_NAMES, PROFILES), ("programs", ("malloc-large",), PROFILES),
            ("split-calls", CALL_NAMES, TRACE_PROFILES),
            ("split-large", ("malloc-large",), TRACE_PROFILES)):
        for test in tests:
            for r in range(1, plan["rounds"] + 1, 2):
                a = sorted((index[phase, r, test, p] for p in profiles), key=lambda x: x["position"])
                b = sorted((index[phase, r + 1, test, p] for p in profiles), key=lambda x: x["position"])
                if (list(x["position"] for x in a) != list(range(len(profiles)))
                        or list(x["position"] for x in b) != list(range(len(profiles)))
                        or [x["profile"] for x in a] != [x["profile"] for x in b][::-1]):
                    raise ValueError("unbalanced paired order")
    return index


def load_host(folder):
    if json.loads((folder / "complete.json").read_text()) != {"schema": 1, "complete": True}:
        raise ValueError("missing completion marker")
    manifest = json.loads((folder / "manifest.json").read_text())
    validate_manifest(manifest)
    fixed_bytes = (folder / "fixed-manifest.json").read_bytes()
    expected_hash = "58fee0a31eeab79d7a44868b095b511b6b01d1f275956cf364a293e5897586ba"
    if (hashlib.sha256(fixed_bytes).hexdigest() != expected_hash
            or json.loads(fixed_bytes) != manifest["fixed_manifest"]):
        raise ValueError("wrong original runtime manifest")
    plan = json.loads((folder / "plan.json").read_text())
    machine = json.loads((folder / "machine.json").read_text())
    if (machine["architecture"] != "aarch64" or machine["vm"] not in range(1, 6)
            or machine["mode"] not in ("madvise", "always")
            or "[" + machine["mode"] + "]" not in machine["thp"]
            or not machine["lscpu"]["lscpu"] or "MemTotal:" not in machine["meminfo"]
            or not machine["image_version"] or not machine["image_os"]
            or not str(machine["run_id"]).isdigit() or machine["page_size"] <= 0
            or machine["source_commit"] != manifest["current_commit"]
            or machine["uname"]["machine"] != "aarch64"):
        raise ValueError("incomplete or inconsistent ARM machine metadata")
    rows = [json.loads(line) for line in (folder / "results.jsonl").read_text().splitlines()]
    index = validate_grid(rows, plan)
    root, original_out = Path(plan["root"]), Path(plan["out"])
    if not root.is_absolute() or not original_out.is_absolute():
        raise ValueError("execution roots must be absolute")
    work = set()
    for row in rows:
        raw = f"raw/{row['phase']}/{row['round']:02d}/{row['test']}/{row['profile']}"
        if row["raw"] != raw:
            raise ValueError("wrong raw result path")
        directory = folder / raw
        for name in ("stdout", "stderr", "launcher.stdout", "launcher.stderr", "invocation.json"):
            if not (directory / name).is_file():
                raise ValueError("missing raw file: " + str(directory / name))
        expected = task_argv(root, row["phase"], row["test"], plan["seed"] * 1000 + row["round"])
        if (row["argv"] != command(root, original_out / raw, expected)
                or row["environment"] != environment(root, manifest, row["profile"])):
            raise ValueError("wrong workload arguments or configuration")
        inv = json.loads((directory / "invocation.json").read_text())
        for field in ("phase", "test", "profile", "round", "raw", "argv", "environment",
                      "started_unix", "launcher_status"):
            if inv[field] != row[field]:
                raise ValueError("inconsistent invocation metadata")
        usage = json.loads((directory / "launcher.stdout").read_text())
        validate_usage(usage)
        if any(row[key] != value for key, value in usage.items()) or (directory / "launcher.stderr").read_text():
            raise ValueError("inconsistent launcher result")
        v = verification((directory / "stderr").read_text(), manifest, row["profile"])
        if v != row["verification"]:
            raise ValueError("inconsistent provider output")
        payload = parse_payload(row["phase"], (directory / "stdout").read_text(),
                                family(row["profile"])[0] == "trace")
        if payload != row["result"]:
            raise ValueError("record differs from raw measured output")
        if row["phase"] == "split-large":
            work.add((payload["seed"], payload["iterations"], payload["bytes_written"],
                      payload["checksum"], payload["free_count"]))
    if len(work) != 1:
        raise ValueError("large split profiles performed different work")
    return {"plan": plan, "machine": machine, "manifest": manifest, "index": index}


def paired(group, phase, test, profile, reference, getter):
    centers, values, references = [], [], []
    for host in group:
        logs, va, vb = [], [], []
        for r in range(1, 13):
            a = getter(host["index"][phase, r, test, profile])
            b = getter(host["index"][phase, r, test, reference])
            if a is None or b is None or not math.isfinite(a) or not math.isfinite(b) or min(a, b) <= 0:
                return {"available": False, "reason": "unsupported tail or non-positive ratio operand"}
            logs.append(math.log(a / b)); va.append(a); vb.append(b)
        centers.append(statistics.median(logs))
        values.append(statistics.median(va)); references.append(statistics.median(vb))
    mean = statistics.mean(centers)
    span = 2.7764451051977987 * statistics.stdev(centers) / math.sqrt(5)
    return {"available": True, "ratio": math.exp(mean),
            "ci95": [math.exp(mean - span), math.exp(mean + span)],
            "value_median": statistics.median(values), "reference_median": statistics.median(references)}


def call_getter(metric):
    if metric == "allocation_rate":
        return lambda row: row["result"][metric]
    stem, q = metric.rsplit("_", 1)
    _, index, minimum = next(x for x in QUANTILES if x[0] == q)
    count = {"malloc": "malloc_count", "free": "free_count",
             "alloc_only": "alloc_only_count", "write_only": "write_only_count"}[stem]
    return lambda row: (row["result"][stem + "_ns"][index]
                        if row["result"][count] >= minimum else None)


def report(hosts):
    if len(hosts) != 10:
        raise ValueError("exactly ten complete ARM VM artifacts required")
    if len({h["machine"]["run_id"] for h in hosts}) != 1:
        raise ValueError("mixed workflow runs")
    if any(h["manifest"] != hosts[0]["manifest"] for h in hosts):
        raise ValueError("mixed diagnostic bundle identities")
    output = {"schema": 1, "manifest": hosts[0]["manifest"], "modes": {}}
    call_metrics = ("allocation_rate", "malloc_p99", "malloc_p999", "free_p99", "free_p999")
    for mode in ("madvise", "always"):
        group = [h for h in hosts if h["machine"]["mode"] == mode]
        if (len(group) != 5 or {h["machine"]["vm"] for h in group} != set(range(1, 6))
                or len({h["plan"]["seed"] for h in group}) != 5):
            raise ValueError("five distinct paired VMs required per THP mode")
        entry = {"machines": [h["machine"] for h in group], "comparisons": {}, "split": {}, "events": {}}
        for profile in PROFILES:
            name, budget = family(profile)
            references = (f"old-{budget}",) if name in ("old", "current") else (f"current-{budget}", f"old-{budget}")
            comparisons = entry["comparisons"][profile] = {}
            for ref in references:
                result = {"calls": {}, "malloc-large": {}}
                for test in CALL_NAMES:
                    result["calls"][test] = {metric: paired(group, "calls", test, profile, ref, call_getter(metric))
                                             for metric in call_metrics}
                for metric in ("elapsed_s", "cpu_s", "max_rss_kb", "minor_faults"):
                    result["malloc-large"][metric] = paired(group, "programs", "malloc-large", profile, ref,
                                                           lambda row, m=metric: row[m])
                comparisons[ref] = result
        for budget in (10, 50):
            current, old = f"current-{budget}", f"old-{budget}"
            split = entry["split"][str(budget)] = {"calls": {}, "malloc-large": {}}
            for test in CALL_NAMES:
                split["calls"][test] = {metric: paired(group, "split-calls", test, current, old, call_getter(metric))
                                        for metric in ("malloc_p99", "malloc_p999", "free_p99", "free_p999",
                                                       "alloc_only_p99", "alloc_only_p999",
                                                       "write_only_p99", "write_only_p999")}
            for phase in ("allocation", "writes", "old_free"):
                split["malloc-large"][phase] = {
                    "mean_ns": paired(group, "split-large", "malloc-large", current, old,
                                      lambda row, p=phase: row["result"]["phases"][p]["total_ns"]
                                      / row["result"]["phases"][p]["count"]),
                    "minor_faults": {name: [statistics.median(h["index"]["split-large", r, "malloc-large", f"{name}-{budget}"]
                                                             ["result"]["phases"][phase]["minor_faults"]
                                                             for r in range(1, 13)) for h in group]
                                     for name in ("old", "current", "trace")},
                }
            events = entry["events"][str(budget)] = {"calls": {}, "malloc-large": {}}
            for test in CALL_NAMES:
                observed = []
                for host in group:
                    for r in range(1, 13):
                        row = host["index"]["split-calls", r, test, f"trace-{budget}"]
                        observed.append({"vm": host["machine"]["vm"], "round": r,
                                         "malloc_count": row["result"]["malloc_count"],
                                         "free_count": row["result"]["free_count"],
                                         "malloc_tail_total_calls": row["result"]["malloc_tail_total_calls"],
                                         "free_tail_total_calls": row["result"]["free_tail_total_calls"],
                                         "events": row["result"]["events"]})
                events["calls"][test] = observed
            for phase in ("allocation", "writes", "old_free"):
                events["malloc-large"][phase] = {
                    event: sum(host["index"]["split-large", r, "malloc-large", f"trace-{budget}"]
                               ["result"]["phases"][phase]["event_calls"][bit]
                               for host in group for r in range(1, 13))
                    for bit, event in enumerate(EVENT_NAMES)}
        output["modes"][mode] = entry
    return output


def markdown(data):
    lines = ["# ARM diagnosis against v0.3.0", "",
             "Five VMs per THP mode, twelve paired rounds. Ratios are profile/reference.",
             "Higher throughput is better. Lower latency, elapsed time, CPU and RSS are better.",
             "Instrumentation is confined to separate mechanistic runs.", ""]
    def ratio(item):
        if not item["available"]:
            return "NA"
        return f"{item['ratio']:.3f} [{item['ci95'][0]:.3f}, {item['ci95'][1]:.3f}]"
    for mode, entry in data["modes"].items():
        lines += [f"## THP {mode}", "",
                  "### Unmodified current vs v0.3.0", "",
                  "| Budget | Workload | Throughput ratio | Allocation p99 | Allocation p99.9 | Free p99.9 |",
                  "| --- | --- | ---: | ---: | ---: | ---: |"]
        for budget in (10, 50):
            result = entry["comparisons"][f"current-{budget}"][f"old-{budget}"]
            for test in CALL_NAMES:
                m = result["calls"][test]
                lines.append("| " + " | ".join([str(budget / 10) + "%", test,
                    *[ratio(m[k]) for k in ("allocation_rate", "malloc_p99", "malloc_p999", "free_p999")]]) + " |")
        lines += ["", "Unmodified whole-program malloc-large vs v0.3.0:", "",
                  "| Budget | Elapsed ratio | CPU ratio | Peak RSS ratio | Minor-fault ratio |",
                  "| --- | ---: | ---: | ---: | ---: |"]
        for budget in (10, 50):
            m = entry["comparisons"][f"current-{budget}"][f"old-{budget}"]["malloc-large"]
            lines.append("| " + " | ".join([str(budget / 10) + "%",
                *[ratio(m[k]) for k in ("elapsed_s", "cpu_s", "max_rss_kb", "minor_faults")]]) + " |")
        lines += ["", "### One intervention at a time, vs current", "",
                  "| Budget | Intervention | burst4 throughput | burst4 allocation p99.9 | burst4 free p99.9 | malloc-large elapsed | malloc-large RSS |",
                  "| --- | --- | ---: | ---: | ---: | ---: | ---: |"]
        for budget in (10, 50):
            for name in FAMILIES:
                if name in ("old", "current"):
                    continue
                result = entry["comparisons"][f"{name}-{budget}"][f"current-{budget}"]
                m = result["calls"]["burst4"]
                lines.append("| " + " | ".join([str(budget / 10) + "%", name,
                    ratio(m["allocation_rate"]), ratio(m["malloc_p999"]), ratio(m["free_p999"]),
                    ratio(result["malloc-large"]["elapsed_s"]), ratio(result["malloc-large"]["max_rss_kb"])]) + " |")
        lines += ["", "### Split calls, current vs old (diagnostic only)", "",
                  "| Budget | Workload | malloc-only p99 | malloc-only p99.9 | Payload-write p99.9 | Free p99.9 |",
                  "| --- | --- | ---: | ---: | ---: | ---: |"]
        for budget, split in entry["split"].items():
            for test, m in split["calls"].items():
                lines.append("| " + " | ".join([str(int(budget) / 10) + "%", test,
                    *[ratio(m[k]) for k in ("alloc_only_p99", "alloc_only_p999", "write_only_p999", "free_p999")]]) + " |")
        lines += ["", "### Split large workload, current vs old (diagnostic only)", "",
                  "| Budget | Phase | Mean time ratio | Current mean, ns | Old mean, ns |",
                  "| --- | --- | ---: | ---: | ---: |"]
        for budget, split in entry["split"].items():
            for phase, m in split["malloc-large"].items():
                z = m["mean_ns"]
                lines.append("| " + " | ".join([str(int(budget) / 10) + "%", phase, ratio(z),
                    f"{z['value_median']:.1f}" if z["available"] else "NA",
                    f"{z['reference_median']:.1f}" if z["available"] else "NA"]) + " |")
        lines += ["", "Full split-call tails, events, fault counts, all workloads and intervals are in report.json.", ""]
    lines += ["A maintenance-suppressed control can retain more memory and incur fewer later faults.",
              "It does not remove all learner bookkeeping. small-off changes the allocation base.",
              "Function-entry events indicate visits, not successful learning updates.",
              "Trace timings do not replace the uninstrumented performance comparison."]
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifacts", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    folders = sorted(p.parent for p in args.artifacts.rglob("results.jsonl"))
    data = report([load_host(folder) for folder in folders])
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "report.json").write_text(json.dumps(data, indent=2) + "\n")
    (args.output / "RESULTS.md").write_text(markdown(data))
    print(markdown(data))


if __name__ == "__main__":
    main()

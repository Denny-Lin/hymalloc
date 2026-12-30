# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Validate native paired write-tail experiments and report every selected load."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import statistics

from common import (CALL_NAMES, PHASE_ROUNDS, PROGRAM_NAMES, PROFILES, command,
                    environment, family, grid, parse_payload, task_argv,
                    validate_manifest, validate_usage, verification)

QUANTILES = (("p99", 0, 1000), ("p999", 1, 10000), ("p9999", 2, 100000))
FIXED_HASHES = {
    "aarch64": "58fee0a31eeab79d7a44868b095b511b6b01d1f275956cf364a293e5897586ba",
    "x86_64": "c5257ffdc102a4b06aa7c693cde5fb013a6bfaf15a521b94d439a7fa05fa655c",
}
TESTS = {"calls": CALL_NAMES, "programs": PROGRAM_NAMES, "split-calls": ("burst4",)}
RESOURCES = ("elapsed_s", "cpu_s", "max_rss_kb", "minor_faults")


def validate_grid(rows, plan):
    if (plan["schema"] != 1 or plan["phase_rounds"] != PHASE_ROUNDS
            or plan["profiles"] != list(PROFILES) or plan["calls"] != list(CALL_NAMES)
            or plan["programs"] != list(PROGRAM_NAMES)
            or type(plan["seed"]) is not int or plan["seed"] <= 0):
        raise ValueError("unexpected write-tail plan")
    expected, index = grid(), {}
    for row in rows:
        key = row["phase"], row["round"], row["test"], row["profile"]
        if key not in expected or key in index:
            raise ValueError("unexpected or duplicate result")
        if row["launcher_status"] != 0 or row["wait_status"] != 0:
            raise ValueError("failed result")
        index[key] = row
    if set(index) != expected:
        raise ValueError("incomplete write-tail grid")
    for phase, tests in TESTS.items():
        for test in tests:
            for r in range(1, PHASE_ROUNDS[phase] + 1, 2):
                a = sorted((index[phase, r, test, p] for p in PROFILES), key=lambda x: x["position"])
                b = sorted((index[phase, r + 1, test, p] for p in PROFILES), key=lambda x: x["position"])
                if (list(x["position"] for x in a) != list(range(len(PROFILES)))
                        or list(x["position"] for x in b) != list(range(len(PROFILES)))
                        or [x["profile"] for x in a] != [x["profile"] for x in b][::-1]):
                    raise ValueError("unbalanced paired order")
    return index


def validate_invocation(row, plan, manifest):
    root, out = Path(plan["root"]), Path(plan["out"])
    if not root.is_absolute() or not out.is_absolute():
        raise ValueError("execution roots must be absolute")
    raw = f"raw/{row['phase']}/{row['round']:02d}/{row['test']}/{row['profile']}"
    if row["raw"] != raw:
        raise ValueError("wrong raw result path")
    expected = task_argv(root, row["phase"], row["test"], plan["seed"] * 1000 + row["round"])
    if (row["argv"] != command(root, out / raw, expected, row["test"], manifest)
            or row["environment"] != environment(root, manifest, row["profile"])):
        raise ValueError("wrong workload arguments or configuration")
    started = row["started_unix"]
    if not isinstance(started, (int, float)) or not math.isfinite(started) or started <= 0:
        raise ValueError("invalid invocation timestamp")


def validate_raw(row, directory, manifest):
    for name in ("stdout", "stderr", "launcher.stdout", "launcher.stderr", "invocation.json"):
        if not (directory / name).is_file():
            raise ValueError("missing raw file: " + str(directory / name))
    invocation = json.loads((directory / "invocation.json").read_text())
    for field in ("phase", "test", "profile", "round", "raw", "argv", "environment",
                  "started_unix", "launcher_status"):
        if invocation[field] != row[field]:
            raise ValueError("inconsistent invocation metadata")
    usage = json.loads((directory / "launcher.stdout").read_text())
    validate_usage(usage)
    if (row["launcher_status"] != 0 or usage["wait_status"] != 0
            or any(row[key] != value for key, value in usage.items())
            or (directory / "launcher.stderr").read_text()):
        raise ValueError("inconsistent or failed launcher result")
    verified = verification((directory / "stderr").read_text(), manifest, row["profile"])
    if verified != row["verification"]:
        raise ValueError("inconsistent provider output")
    payload = parse_payload(row["phase"], row["test"], (directory / "stdout").read_text())
    if payload != row["result"]:
        raise ValueError("record differs from raw measured output")


def load_host(folder):
    if json.loads((folder / "complete.json").read_text()) != {"schema": 1, "complete": True}:
        raise ValueError("missing completion marker")
    manifest = json.loads((folder / "manifest.json").read_text())
    validate_manifest(manifest)
    architecture = manifest["architecture"]
    fixed_bytes = (folder / "fixed-manifest.json").read_bytes()
    if (hashlib.sha256(fixed_bytes).hexdigest() != FIXED_HASHES[architecture]
            or json.loads(fixed_bytes) != manifest["fixed_manifest"]):
        raise ValueError("wrong original fixed bundle manifest")
    plan = json.loads((folder / "plan.json").read_text())
    machine = json.loads((folder / "machine.json").read_text())
    if (machine["architecture"] != architecture or machine["vm"] not in range(1, 4)
            or machine["mode"] != "madvise" or "[madvise]" not in machine["thp"]
            or not machine["lscpu"]["lscpu"] or "MemTotal:" not in machine["meminfo"]
            or not machine["image_version"] or not machine["image_os"]
            or not str(machine["run_id"]).isdigit() or machine["page_size"] <= 0
            or machine["source_commit"] != manifest["source_commit"]
            or machine["uname"]["machine"] != architecture):
        raise ValueError("incomplete or inconsistent machine metadata")
    rows = [json.loads(line) for line in (folder / "results.jsonl").read_text().splitlines()]
    index = validate_grid(rows, plan)
    previous_start = 0
    for row in rows:
        validate_invocation(row, plan, manifest)
        if row["started_unix"] < previous_start:
            raise ValueError("records are not in invocation order")
        previous_start = row["started_unix"]
        validate_raw(row, folder / row["raw"], manifest)
    return {"plan": plan, "machine": machine, "manifest": manifest, "index": index}


def paired(group, phase, test, profile, reference, getter):
    if len(group) != 3:
        raise ValueError("three paired VM centers required")
    centers, values, references = [], [], []
    for host in group:
        logs, va, vb = [], [], []
        for r in range(1, PHASE_ROUNDS[phase] + 1):
            a = getter(host["index"][phase, r, test, profile])
            b = getter(host["index"][phase, r, test, reference])
            if (a is None or b is None or not math.isfinite(a) or not math.isfinite(b)
                    or min(a, b) <= 0):
                return {"available": False, "reason": "unsupported tail or non-positive ratio operand"}
            logs.append(math.log(a / b))
            va.append(a)
            vb.append(b)
        centers.append(statistics.median(logs))
        values.append(statistics.median(va))
        references.append(statistics.median(vb))
    mean = statistics.mean(centers)
    span = 4.302652729696142 * statistics.stdev(centers) / math.sqrt(3)
    return {"available": True, "ratio": math.exp(mean),
            "ci95": [math.exp(mean - span), math.exp(mean + span)],
            "vm_log_ratio_centers": centers,
            "value_median": statistics.median(values),
            "reference_median": statistics.median(references)}


def call_getter(metric):
    if metric == "allocation_rate":
        return lambda row: row["result"][metric]
    stem, q = metric.rsplit("_", 1)
    _, index, minimum = next(x for x in QUANTILES if x[0] == q)
    count = {"malloc": "malloc_count", "free": "free_count",
             "alloc_only": "alloc_only_count", "write_only": "write_only_count"}[stem]
    return lambda row: (row["result"][stem + "_ns"][index]
                        if row["result"][count] >= minimum else None)


def program_cost(row):
    result = row["result"]
    return 1 / result["reported_rate"] if result is not None else row["elapsed_s"]


def decision(item, higher_better=False):
    if not item["available"]:
        return "unavailable"
    low, high = item["ci95"]
    if higher_better:
        return "regression" if high < 1 else "improvement" if low > 1 else "inconclusive"
    return "regression" if low > 1 else "improvement" if high < 1 else "inconclusive"


def assessment(comparison):
    gates = []
    for test, metrics in comparison["calls"].items():
        for metric in ("allocation_rate", "malloc_p99", "malloc_p999", "free_p99", "free_p999"):
            gates.append({"phase": "calls", "test": test, "metric": metric,
                          "decision": decision(metrics[metric], metric == "allocation_rate")})
    for test, metrics in comparison["programs"].items():
        gates.append({"phase": "programs", "test": test, "metric": "cost",
                      "decision": decision(metrics["cost"])})
    regressions = [g for g in gates if g["decision"] == "regression"]
    unresolved = [g for g in gates if g["decision"] in ("inconclusive", "unavailable")]
    return {"status": "reject" if regressions else "inconclusive" if unresolved else "passes-measured-gates",
            "regressions": regressions, "unresolved": unresolved,
            "automatic_product_acceptance": False}


def report(hosts):
    if len(hosts) != 6 or len({h["machine"]["run_id"] for h in hosts}) != 1:
        raise ValueError("exactly six VM artifacts from one workflow run required")
    identities = ("source_commit", "current_commit", "src_tree", "old_commit")
    if any(any(h["manifest"][key] != hosts[0]["manifest"][key] for key in identities) for h in hosts):
        raise ValueError("mixed source identities")
    output = {"schema": 1, "architectures": {}}
    call_metrics = ("allocation_rate", "malloc_p99", "malloc_p999", "malloc_p9999",
                    "free_p99", "free_p999", "free_p9999")
    for architecture in ("aarch64", "x86_64"):
        group = sorted((h for h in hosts if h["machine"]["architecture"] == architecture),
                       key=lambda h: h["machine"]["vm"])
        if (len(group) != 3 or {h["machine"]["vm"] for h in group} != {1, 2, 3}
                or len({h["plan"]["seed"] for h in group}) != 3
                or any(h["manifest"] != group[0]["manifest"] for h in group)):
            raise ValueError("three distinct same-bundle VMs required per architecture")
        entry = {"manifest": group[0]["manifest"], "machines": [h["machine"] for h in group],
                 "comparisons": {}, "candidate_assessments": {}}
        for profile in PROFILES:
            name, budget = family(profile)
            comparisons = entry["comparisons"][profile] = {}
            for reference in (f"current-{budget}", f"old-{budget}"):
                item = {"calls": {}, "programs": {}, "split-calls": {}}
                for test in CALL_NAMES:
                    metrics = {metric: paired(group, "calls", test, profile, reference, call_getter(metric))
                               for metric in call_metrics}
                    metrics.update({metric: paired(group, "calls", test, profile, reference,
                                                   lambda row, m=metric: row[m]) for metric in RESOURCES})
                    item["calls"][test] = metrics
                for test in PROGRAM_NAMES:
                    metrics = {metric: paired(group, "programs", test, profile, reference,
                                              lambda row, m=metric: row[m]) for metric in RESOURCES}
                    metrics["cost"] = paired(group, "programs", test, profile, reference, program_cost)
                    metrics["cost_basis"] = "inverse_reported_rate" if test in ("larsonN", "rptestN") else "elapsed_s"
                    item["programs"][test] = metrics
                split = {metric: paired(group, "split-calls", "burst4", profile, reference, call_getter(metric))
                         for metric in (*call_metrics, "alloc_only_p99", "alloc_only_p999",
                                        "write_only_p99", "write_only_p999")}
                for phase, count in (("allocation", "malloc_count"), ("writes", "malloc_count"),
                                     ("malloc_and_writes", "malloc_count"), ("free", "free_count")):
                    split[phase + "_mean_ns"] = paired(group, "split-calls", "burst4", profile, reference,
                        lambda row, p=phase, c=count: row["result"]["phase_ns"][p] / row["result"][c])
                item["split-calls"]["burst4"] = split
                comparisons[reference] = item
            if name not in ("old", "current", "same"):
                entry["candidate_assessments"][profile] = assessment(comparisons[f"current-{budget}"])
        output["architectures"][architecture] = entry
    return output


def ratio(item):
    if not item["available"]:
        return "NA"
    return f"{item['ratio']:.4g} [{item['ci95'][0]:.4g}, {item['ci95'][1]:.4g}]"


def markdown(data):
    lines = ["# Small-allocation write-tail experiment", "",
             "Three native VMs per architecture. Calls use twelve paired rounds; programs and split calls use six.",
             "Ratios are profile/reference, with 95% Student t intervals across three VM centers (df=2).",
             "Higher throughput and lower latency/program cost are better. CPU and peak RSS are raw process measurements.",
             "Fixed-duration calls and rate-reporting programs can perform unequal work; lower raw CPU/RSS alone is not an efficiency improvement.",
             "Unsupported tails and non-positive ratio operands are NA. Split calls are mechanistic evidence only.", ""]
    for architecture, entry in data["architectures"].items():
        lines += [f"## {architecture}", "", "### Candidate gates against frozen current", "",
                  "| Profile | Assessment | Established regressions | Unresolved gates |",
                  "| --- | --- | ---: | ---: |"]
        for profile, item in entry["candidate_assessments"].items():
            lines.append(f"| {profile} | {item['status']} | {len(item['regressions'])} | {len(item['unresolved'])} |")
        for profile, item in entry["candidate_assessments"].items():
            for regression in item["regressions"]:
                lines.append("")
                lines.append(f"Established regression: {profile}, {regression['phase']}, {regression['test']}, {regression['metric']}.")
        for profile, comparisons in entry["comparisons"].items():
            for reference, comparison in comparisons.items():
                if profile == reference:
                    continue
                lines += ["", f"### {profile} / {reference}", "",
                          "| Calls | Throughput | Allocation p99 | Allocation p99.9 | Free p99 | Free p99.9 | CPU | Peak RSS |",
                          "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |"]
                for test, metrics in comparison["calls"].items():
                    lines.append("| " + " | ".join([test, *[ratio(metrics[key]) for key in
                        ("allocation_rate", "malloc_p99", "malloc_p999", "free_p99", "free_p999", "cpu_s", "max_rss_kb")]]) + " |")
                lines += ["", "| Program | Cost | Cost basis | Elapsed | CPU | Peak RSS | Minor faults |",
                          "| --- | ---: | --- | ---: | ---: | ---: | ---: |"]
                for test, metrics in comparison["programs"].items():
                    lines.append("| " + " | ".join([test, ratio(metrics["cost"]), metrics["cost_basis"],
                        *[ratio(metrics[key]) for key in RESOURCES]]) + " |")
                metrics = comparison["split-calls"]["burst4"]
                lines += ["", "Separate burst4 split-call diagnostic:", "",
                          "| Allocation-only p99 | Allocation-only p99.9 | Write p99 | Write p99.9 | Mean allocation | Mean writes |",
                          "| ---: | ---: | ---: | ---: | ---: | ---: |",
                          "| " + " | ".join(ratio(metrics[key]) for key in
                            ("alloc_only_p99", "alloc_only_p999", "write_only_p99", "write_only_p999",
                             "allocation_mean_ns", "writes_mean_ns")) + " |"]
    lines += ["", "Gate decisions are per-metric and unadjusted for multiple comparisons.",
              "Any established throughput, allocation/free p99/p99.9 or program-cost regression rejects a candidate.",
              "An interval crossing 1 is inconclusive, not proof of equivalence. Resource changes are reported separately.",
              "Passing these workloads does not automatically accept a product or establish a learned policy.",
              "report.json retains all metrics, medians, VM ratio centers, complete gate lists and provenance."]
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

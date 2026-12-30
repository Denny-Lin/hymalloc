# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Validate every planned result and summarize five paired VMs per architecture.

Within a VM: median of twelve paired log ratios. Across five VMs: mean
and a two-sided t interval on those log ratios (df=4). No pooled-call
quantile is inferred from a median of per-run quantiles.
"""
import argparse
import json
import math
from pathlib import Path
import statistics

from run import (CALLS, OWN_TIME, PROFILES, parse_calls, parse_reported,
                 parse_verification, programs, validate_planned_invocation)
from contract import validate_fixed_files, validate_machine, validate_manifest, validate_usage

FIXED = tuple(k for k in programs(Path(".")) if k not in OWN_TIME)
MIN_COUNTS = (1000, 10000, 100000)  # At least ten expected observations in each tail.


def validate_grid(records, plan):
    if plan["profiles"] != list(PROFILES) or plan["programs"] != list(programs(Path("."))):
        raise ValueError("unexpected profile or workload plan")
    if plan["calls"] != [f"{mode}{n}" for mode, n in CALLS]:
        raise ValueError("unexpected calls plan")
    rounds = plan["rounds"]
    if rounds < 2 or rounds % 2:
        raise ValueError("invalid round plan")
    expected = {
        (phase, r, test, profile)
        for phase, tests in (("programs", plan["programs"]), ("calls", plan["calls"]))
        for r in range(1, rounds + 1) for test in tests for profile in PROFILES
    }
    expected |= {("warmup", 0, test, profile)
                 for test in ("cfrac", "espresso", "barnes") for profile in PROFILES}
    indexed = {}
    for row in records:
        key = (row["phase"], row["round"], row["test"], row["profile"])
        if key not in expected or key in indexed:
            raise ValueError(f"unexpected or duplicate result: {key}")
        if row["launcher_status"] != 0 or row["wait_status"] != 0:
            raise ValueError(f"failed result: {key}")
        for field in ("elapsed_s", "cpu_s", "max_rss_kb", "minor_faults"):
            if not math.isfinite(row[field]) or row[field] < 0:
                raise ValueError(f"invalid {field}: {key}")
        if row["elapsed_s"] <= 0 or row["max_rss_kb"] <= 0:
            raise ValueError(f"empty usage: {key}")
        if row["verification"]["profile"] != row["profile"]:
            raise ValueError(f"verification mismatch: {key}")
        if row["phase"] == "programs" and row["test"] in OWN_TIME:
            if not math.isfinite(row["reported_value"]) or row["reported_value"] <= 0:
                raise ValueError(f"missing timed-program result: {key}")
        if row["phase"] == "calls":
            parse_calls(json.dumps(row["calls"]))
        indexed[key] = row
    if set(indexed) != expected:
        raise ValueError(f"missing {len(expected - set(indexed))} planned results")
    for phase, tests in (("programs", plan["programs"]), ("calls", plan["calls"])):
        for r in range(1, rounds + 1, 2):
            for test in tests:
                odd = sorted((indexed[phase, r, test, p] for p in PROFILES),
                             key=lambda row: row["position"])
                even = sorted((indexed[phase, r + 1, test, p] for p in PROFILES),
                              key=lambda row: row["position"])
                if [x["position"] for x in odd] != list(range(len(PROFILES))):
                    raise ValueError("invalid order positions")
                if [x["position"] for x in even] != list(range(len(PROFILES))):
                    raise ValueError("invalid order positions")
                if [x["profile"] for x in odd] != [x["profile"] for x in even][::-1]:
                    raise ValueError("random/reverse order mismatch")
    return indexed


def load_host(folder):
    plan = json.loads((folder / "plan.json").read_text())
    complete = json.loads((folder / "complete.json").read_text())
    if complete != {"schema": 1, "complete": True}:
        raise ValueError(f"missing completion: {folder}")
    records = [json.loads(line) for line in (folder / "results.jsonl").read_text().splitlines()]
    index = validate_grid(records, plan)
    manifest = json.loads((folder / "manifest.json").read_text())
    machine = json.loads((folder / "machine.json").read_text())
    validate_manifest(manifest)
    validate_fixed_files(manifest, (folder / "fixed-manifest.json").read_bytes())
    validate_machine(machine, manifest)
    for row in records:
        validate_planned_invocation(row, plan, manifest)
        raw = folder / row["raw"]
        expected_raw = f'raw/{row["phase"]}/{row["round"]:02d}/{row["test"]}/{row["profile"]}'
        if row["raw"] != expected_raw:
            raise ValueError("wrong raw directory for planned result")
        if not raw.resolve().is_relative_to(folder.resolve()):
            raise ValueError("raw path escaped artifact")
        for name in ("stdout", "stderr", "launcher.stdout", "launcher.stderr", "invocation.json"):
            if not (raw / name).is_file():
                raise ValueError(f"missing raw file: {raw / name}")
        stderr = (raw / "stderr").read_text()
        actual = parse_verification(stderr, row["profile"])
        if actual != row["verification"]:
            raise ValueError("record does not match actual provider log")
        usage = json.loads((raw / "launcher.stdout").read_text())
        validate_usage(usage)
        if any(usage[k] != row[k] for k in usage):
            raise ValueError("record does not match actual usage")
        invocation = json.loads((raw / "invocation.json").read_text())
        for field in ("phase", "test", "round", "profile", "argv", "environment",
                      "started_unix", "launcher_status", "raw"):
            if invocation[field] != row[field]:
                raise ValueError("record does not match invocation identity")
        if (raw / "launcher.stderr").read_text():
            raise ValueError("launcher emitted an error")
        if row["phase"] == "calls":
            if parse_calls((raw / "stdout").read_text()) != row["calls"]:
                raise ValueError("record does not match actual calls")
        if row["phase"] == "programs" and row["test"] in OWN_TIME:
            actual = parse_reported(row["test"], (raw / "stdout").read_text())
            if actual != row["reported_value"]:
                raise ValueError("record does not match actual timed-program result")
    return {"folder": str(folder), "plan": plan, "index": index,
            "manifest": manifest, "machine": machine}


def paired(host, phase, test, profile, getter, reference="glibc"):
    logs, values, baseline = [], [], []
    for r in range(1, host["plan"]["rounds"] + 1):
        a = getter(host["index"][phase, r, test, profile])
        b = getter(host["index"][phase, r, test, reference])
        if a is None or b is None or a <= 0 or b <= 0:
            return None
        logs.append(math.log(a / b))
        values.append(a)
        baseline.append(b)
    return {"log_ratio": statistics.median(logs),
            "value": statistics.median(values), "baseline": statistics.median(baseline)}


def summarize(pairs):
    if len(pairs) != 5 or any(p is None for p in pairs):
        return {"available": False, "reason": "five complete paired VMs required"}
    logs = [p["log_ratio"] for p in pairs]
    mean = statistics.mean(logs)
    margin = 2.7764451051977987 * statistics.stdev(logs) / math.sqrt(5)
    return {"available": True, "ratio": math.exp(mean),
            "ci95": [math.exp(mean - margin), math.exp(mean + margin)],
            "value_median": statistics.median(p["value"] for p in pairs),
            "value_host_range": [min(p["value"] for p in pairs), max(p["value"] for p in pairs)],
            "baseline_median": statistics.median(p["baseline"] for p in pairs)}


def program_group(hosts, profile, field, tests, invert=False, reference="glibc"):
    result = []
    for host in hosts:
        pairs = [paired(host, "programs", t, profile, lambda row: row[field], reference)
                 for t in tests]
        if any(p is None for p in pairs):
            result.append(None)
            continue
        log_ratio = statistics.mean(p["log_ratio"] for p in pairs)
        sign = -1 if invert else 1
        result.append({"log_ratio": sign * log_ratio,
                       "value": math.exp(sign * statistics.mean(math.log(p["value"]) for p in pairs)),
                       "baseline": math.exp(sign * statistics.mean(math.log(p["baseline"]) for p in pairs))})
    return summarize(result)


def calls_getter(metric):
    if metric == "allocation_rate":
        return lambda row: row["calls"]["allocation_rate"]
    function, quantile = metric.split("_p")
    q = {"99": 0, "999": 1, "9999": 2}[quantile]
    def get(row):
        data = row["calls"]
        if data[function + "_count"] < MIN_COUNTS[q]:
            return None
        return data[function + "_ns"][q]
    return get


def report(hosts):
    if len({h["machine"]["run_id"] for h in hosts}) != 1:
        raise ValueError("all architectures must come from one workflow run")
    if len({h["manifest"]["source_commit"] for h in hosts}) != 1:
        raise ValueError("all architectures must use one harness commit")
    groups = {}
    for host in hosts:
        architecture = host["manifest"]["architecture"]
        groups.setdefault(architecture, []).append(host)
    if set(groups) != {"x86_64", "aarch64"} or any(len(g) != 5 for g in groups.values()):
        raise ValueError("exactly five x86 and five ARM artifacts required")
    output = {"schema": 1, "reference": "glibc", "architectures": {}}
    for arch, group in groups.items():
        manifests = [h["manifest"] for h in group]
        if any(m != manifests[0] for m in manifests):
            raise ValueError(f"bundle identities differ: {arch}")
        if len({h["plan"]["seed"] for h in group}) != 5:
            raise ValueError(f"duplicate host seeds: {arch}")
        if len({h["plan"]["rounds"] for h in group}) != 1:
            raise ValueError("different round counts")
        if any(h["plan"]["rounds"] != 12 for h in group):
            raise ValueError("the formal baseline requires twelve rounds")
        if {h["machine"]["vm"] for h in group} != set(range(1, 6)):
            raise ValueError("five different matrix VMs required")
        if len({h["machine"]["run_id"] for h in group}) != 1:
            raise ValueError("artifacts came from different workflow runs")
        entry = {"manifest": manifests[0], "machines": [h["machine"] for h in group],
                 "profiles": {}}
        for profile in PROFILES:
            all_tests = tuple(programs(Path(".")))
            metrics = {
                "fixed11_speed_index": program_group(group, profile, "elapsed_s", FIXED, True),
                "fixed11_cpu_index": program_group(group, profile, "cpu_s", FIXED),
                "fixed11_peak_rss_index": program_group(group, profile, "max_rss_kb", FIXED),
                "all15_peak_rss_index": program_group(group, profile, "max_rss_kb", all_tests),
                "calls": {}, "programs": {}
            }
            for test in all_tests:
                metrics["programs"][test] = {
                    field: summarize([paired(h, "programs", test, profile,
                                              lambda row, f=field: row[f]) for h in group])
                    for field in ("elapsed_s", "cpu_s", "max_rss_kb")
                }
                if test in OWN_TIME:
                    # The rptest timer uses CLOCK_MONOTONIC despite printing
                    # 'ops/CPU second'. It is not measured OS CPU efficiency.
                    description = ("operations divided by summed measured worker intervals using CLOCK_MONOTONIC"
                                   if test == "rptestN" else "benchmark-reported operation rate")
                    unit = "ops/measured worker-second" if test == "rptestN" else (
                        "frees/s" if test == "xmalloc-testN" else "reported operations/s")
                    metrics["programs"][test]["reported_metric"] = {
                        "description": description, "unit": unit,
                        "higher_is_better": True,
                        **summarize([paired(h, "programs", test, profile,
                                             lambda row: row["reported_value"]) for h in group])
                    }
            for mode, threads in CALLS:
                test = f"{mode}{threads}"
                metrics["calls"][test] = {
                    field: summarize([paired(h, "calls", test, profile,
                                              calls_getter(field)) for h in group])
                    for field in ("allocation_rate", "malloc_p99", "malloc_p999",
                                  "malloc_p9999", "free_p99", "free_p999", "free_p9999")
                }
                metrics["calls"][test]["sample_count_range"] = {
                    function: [
                        min(h["index"]["calls", r, test, profile]["calls"][function + "_count"]
                            for h in group for r in range(1, h["plan"]["rounds"] + 1)),
                        max(h["index"]["calls", r, test, profile]["calls"][function + "_count"]
                            for h in group for r in range(1, h["plan"]["rounds"] + 1))]
                    for function in ("malloc", "free")}
            entry["profiles"][profile] = metrics
        # Direct paired ratios avoid dividing separately summarized ratios
        # against glibc, which would lose within-round pairing.
        entry["hymalloc_comparisons"] = {}
        for profile in ("hymalloc-1", "hymalloc-5"):
            comparisons = entry["hymalloc_comparisons"][profile] = {}
            for reference in ("glibc", "glibc-trim", "google", "google-bg", "jemalloc", "mimalloc"):
                comparison = {
                    "fixed11_speed_index": program_group(group, profile, "elapsed_s", FIXED,
                                                         True, reference),
                    "fixed11_cpu_index": program_group(group, profile, "cpu_s", FIXED,
                                                       reference=reference),
                    "fixed11_peak_rss_index": program_group(group, profile, "max_rss_kb", FIXED,
                                                            reference=reference),
                    "calls": {},
                }
                for mode, threads in CALLS:
                    test = f"{mode}{threads}"
                    comparison["calls"][test] = {
                        field: summarize([paired(h, "calls", test, profile,
                                                  calls_getter(field), reference) for h in group])
                        for field in ("allocation_rate", "malloc_p99", "malloc_p999",
                                      "malloc_p9999", "free_p99", "free_p999", "free_p9999")
                    }
                comparisons[reference] = comparison
        output["architectures"][arch] = entry
    return output


def markdown(data):
    lines = ["# hymalloc and fixed competitors", "",
             "Twelve paired random/reverse rounds on five VMs per architecture.",
             "Calls throughput and tails below are the four-thread burst workload.",
             "malloc latency includes payload writes and clock measurement overhead.",
             "Quantiles are medians of per-run quantiles, not a pooled-call quantile.",
             "RSS is observed process peak over eleven fixed-work programs.",
             "It is not idle retention or heap-only memory.", ""]
    first = next(iter(data["architectures"].values()))["manifest"]
    lines += [f'Candidate: hymalloc {first["hymalloc"]["version"]}, '
              f'source tree `{first["hymalloc"]["source_tree"]}`.',
              f'Competitor binaries reused from run {first["fixed_origin"]["run_id"]}. '
              'All timings below are new measurements on the same VMs.', ""]
    def number(item, divisor=1):
        return f'{item["value_median"] / divisor:.3f}' if item["available"] else "NA"
    def ratio(item):
        if not item["available"]:
            return "NA"
        low, high = item["ci95"]
        return f'{item["ratio"]:.3f} [{low:.3f}, {high:.3f}]'
    for arch, entry in data["architectures"].items():
        lines += [f"## {arch}", "",
                  "| Profile | Allocations/s | malloc+write p99 us | p99.9 us | Peak RSS index vs glibc [95% CI] |",
                  "| --- | ---: | ---: | ---: | ---: |"]
        for profile, metrics in entry["profiles"].items():
            call = metrics["calls"]["burst4"]
            lines.append(f'| {profile} | {number(call["allocation_rate"])} | '
                         f'{number(call["malloc_p99"], 1000)} | '
                         f'{number(call["malloc_p999"], 1000)} | '
                         f'{ratio(metrics["fixed11_peak_rss_index"])} |')
        lines += ["", "Full per-workload results, counts, paired ratios and intervals are in report.json.", ""]
        lines += ["Direct hymalloc/reference ratios with 95% intervals follow.",
                  "Higher throughput is better. Lower tails, CPU and RSS are better.",
                  "An interval crossing 1 does not establish a difference in this experiment.", "",
                  "| hymalloc | Reference | Burst4 throughput | p99 | p99.9 | Fixed11 CPU | Peak RSS |",
                  "| --- | --- | ---: | ---: | ---: | ---: | ---: |"]
        for profile, comparisons in entry["hymalloc_comparisons"].items():
            for reference, metrics in comparisons.items():
                call = metrics["calls"]["burst4"]
                cells = [profile, reference, ratio(call["allocation_rate"]),
                         ratio(call["malloc_p99"]), ratio(call["malloc_p999"]),
                         ratio(metrics["fixed11_cpu_index"]), ratio(metrics["fixed11_peak_rss_index"])]
                lines.append("| " + " | ".join(cells) + " |")
        lines.append("")
    return "\n".join(lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("artifacts", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    folders = sorted(p.parent for p in args.artifacts.rglob("results.jsonl"))
    if len(folders) != 10:
        raise ValueError(f"expected ten artifacts, got {len(folders)}")
    data = report([load_host(folder) for folder in folders])
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "report.json").write_text(json.dumps(data, indent=2) + "\n")
    (args.output / "RESULTS.md").write_text(markdown(data) + "\n")
    print(markdown(data))


if __name__ == "__main__":
    main()

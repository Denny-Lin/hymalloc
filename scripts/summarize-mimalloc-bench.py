#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Summarize the output of mimalloc-bench.sh: for each test, the median
# time and maximum resident set size of upstream, and those of the other
# configurations relative to upstream, with the geometric mean over all
# tests in the last row.  Runs that failed are left out and counted.  A
# ratio that cannot be computed, because a configuration has no
# successful run or upstream took no measurable time, is shown as NA and
# left out of the geometric mean.
#
# Usage: summarize-mimalloc-bench.py FILE

import csv
import math
import statistics
import sys

CONFIGS = ["upstream", "patched-off", "patched-1%", "patched-5%"]


def median(values):
    return statistics.median(values) if values else math.nan


def ratio(value, base):
    if math.isnan(value) or math.isnan(base) or base <= 0 or value <= 0:
        return math.nan
    return value / base


def cell(x, fmt):
    return "NA" if math.isnan(x) else fmt.format(x)


def geomean(logs):
    return math.exp(statistics.mean(logs)) if logs else math.nan


def main():
    time = {}
    rss = {}
    failed = {}
    tests = []
    with open(sys.argv[1], newline="") as f:
        for row in csv.DictReader(f):
            key = (row["test"], row["config"])
            if row["test"] not in tests:
                tests.append(row["test"])
            if row["status"] != "0" or row["time_s"] == "NA":
                failed[key] = failed.get(key, 0) + 1
                continue
            time.setdefault(key, []).append(float(row["time_s"]))
            rss.setdefault(key, []).append(float(row["max_rss_kb"]) / 1024)

    others = CONFIGS[1:]
    header = (["Test", "upstream s"] + [c + " time" for c in others]
              + ["upstream MB"] + [c + " RSS" for c in others])
    print("| " + " | ".join(header) + " |")
    print("| --- |" + " ---: |" * (len(header) - 1))
    logs = {(c, k): [] for c in others for k in ("time", "rss")}
    for test in tests:
        base_t = median(time.get((test, "upstream")))
        base_r = median(rss.get((test, "upstream")))
        cells = [test, cell(base_t, "{:.3f}")]
        rss_cells = [cell(base_r, "{:.0f}")]
        for c in others:
            t = ratio(median(time.get((test, c))), base_t)
            r = ratio(median(rss.get((test, c))), base_r)
            cells.append(cell(t, "{:.3f}"))
            rss_cells.append(cell(r, "{:.3f}"))
            if not math.isnan(t):
                logs[(c, "time")].append(math.log(t))
            if not math.isnan(r):
                logs[(c, "rss")].append(math.log(r))
        print("| " + " | ".join(cells + rss_cells) + " |")

    cells = ["geometric mean", ""]
    rss_cells = [""]
    for c in others:
        cells.append(cell(geomean(logs[(c, "time")]), "{:.3f}"))
        rss_cells.append(cell(geomean(logs[(c, "rss")]), "{:.3f}"))
    print("| " + " | ".join(cells + rss_cells) + " |")

    if failed:
        print()
        for (test, c), n in sorted(failed.items()):
            print(f"failed: {test} {c}: {n} runs")


main()

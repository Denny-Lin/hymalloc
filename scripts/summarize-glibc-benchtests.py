#!/usr/bin/env python3
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Summarize the output of glibc-benchtests.sh.  For bench-malloc-thread,
# print the median time per iteration of each thread count and
# configuration, in the timing units of the benchmark.  For
# bench-malloc-simple, print for each block size, and over all of them,
# the geometric mean over its cases of the median time relative to
# upstream.  Maximum resident set sizes are compared the same way.
#
# Usage: summarize-glibc-benchtests.py OUT_DIR [BASE]
#
# BASE is the configuration that the others are compared with,
# upstream by default.  patched-off runs the same build as the patched
# configurations, so it separates the cost of the feature from the
# differences between builds.

import glob
import json
import math
import os
import statistics
import sys

CONFIGS = ["upstream", "patched-off", "patched-1%", "patched-5%"]
TIMING = set()


def load(out):
    """Return {(config, file): {field: [values over rounds]}}."""
    data = {}
    for path in glob.glob(os.path.join(out, "*", "*", "bench-malloc-*.out")):
        config = os.path.basename(os.path.dirname(path))
        name = os.path.basename(path)
        with open(path) as f:
            result = json.load(f)
        TIMING.add(result["timing_type"])
        fields = result["functions"]["malloc"][""]
        entry = data.setdefault((config, name), {})
        for k, v in fields.items():
            entry.setdefault(k, []).append(v)
    return data


def median(data, config, name, field):
    values = data.get((config, name), {}).get(field)
    return statistics.median(values) if values else math.nan


def main():
    data = load(sys.argv[1])
    ref = sys.argv[2] if len(sys.argv) > 2 else "upstream"
    others = [c for c in CONFIGS if c != ref]
    names = sorted({n for _, n in data})

    units = sorted({t for t in TIMING})
    print("bench-malloc-thread, median time per iteration in"
          f" {', '.join(units)} units:")
    print()
    print("| Threads | " + " | ".join(CONFIGS) + " | max RSS MB, "
          + " / ".join(CONFIGS) + " |")
    print("| ---: |" + " ---: |" * (len(CONFIGS) + 1))
    for name in sorted((n for n in names if "thread" in n),
                       key=lambda n: int(n.split("-")[-1].split(".")[0])):
        threads = name.split("-")[-1].split(".")[0]
        cells = [threads]
        for c in CONFIGS:
            t = median(data, c, name, "time_per_iteration")
            cells.append(f"{t:.3f}")
        cells.append(" / ".join(
            f"{median(data, c, name, 'max_rss') / 1024:.0f}"
            for c in CONFIGS))
        print("| " + " | ".join(cells) + " |")

    print()
    print("bench-malloc-simple, geometric mean of the median time relative"
          f" to {ref}:")
    print()
    print("| Block size | " + " | ".join(others) + " |")
    print("| ---: |" + " ---: |" * len(others))
    simple = sorted((n for n in names if "simple" in n),
                    key=lambda n: int(n.split("-")[-1].split(".")[0]))
    for name in simple:
        cells = [name.split("-")[-1].split(".")[0]]
        for c in others:
            logs = []
            for field in data.get((ref, name), {}):
                base = median(data, ref, name, field)
                value = median(data, c, name, field)
                if field.endswith("_time") and base > 0 and value > 0:
                    logs.append(math.log(value / base))
            cells.append(f"{math.exp(statistics.mean(logs)):.3f}"
                         if logs else "NA")
        print("| " + " | ".join(cells) + " |")

    print()
    print("| Configuration | Time, all sizes | Max RSS |")
    print("| --- | ---: | ---: |")
    for c in others:
        t_logs, r_logs = [], []
        for name in simple:
            fields = data.get((ref, name), {})
            for field in fields:
                if not field.endswith("_time"):
                    continue
                base = median(data, ref, name, field)
                value = median(data, c, name, field)
                if base > 0 and value > 0:
                    t_logs.append(math.log(value / base))
            base = median(data, ref, name, "max_rss")
            value = median(data, c, name, "max_rss")
            if base > 0 and value > 0:
                r_logs.append(math.log(value / base))
        t = f"{math.exp(statistics.mean(t_logs)):.3f}" if t_logs else "NA"
        r = f"{math.exp(statistics.mean(r_logs)):.3f}" if r_logs else "NA"
        print(f"| {c} | {t} ({len(t_logs)} values) | {r} |")


main()

# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Print the medians of the output of compare.sh, after checking that
# every planned run produced results and ended with status 0, that the
# hymalloc runs printed the banner of the right budget, and that the
# learning-phases runs went through all three phases.
#
# Usage: python3 compare-summary.py out.txt
#
# Memory is in MiB.  "max ms" is the median over the runs of the longest
# free and malloc pair of each run.  "slow resident %" is, for each 1.5 s
# wait of the slow phase, the mean share of the freed pages that stayed
# resident during the wait; the median is over the waits of all runs,
# and the median of each run is printed after it, since one run can
# learn to release and another not.

import collections
import math
import statistics as st
import sys
from pathlib import Path


def results(test, config, log, counted):
    if not log:
        raise ValueError("missing run")
    exits = [line for line in log if line.startswith("exit ")]
    if exits != ["exit 0"] or log[-1] != "exit 0":
        raise ValueError("expected one final exit 0, got %s" % exits)
    if any("cannot be preloaded" in line for line in log):
        raise ValueError("preload failed")
    banners = [line for line in log if line.startswith("hymalloc ")]
    budget = {"hy1": "1.0%", "hy5": "5.0%"}.get(config)
    if budget:
        if len(banners) != 1 or not banners[0].endswith("release budget " + budget):
            raise ValueError("missing, duplicate or wrong budget banner")
    elif banners:
        raise ValueError("unexpected hymalloc banner")

    rows = [line.split(",") for line in log if line.startswith("run,")]
    if counted:
        totals = [line for line in log if line.startswith("results ")]
        if totals != ["results %d" % len(rows)] or log[-2:-1] != totals:
            raise ValueError("missing or incorrect result count")
    single = test in ("p", "m")
    if single and len(rows) != 1:
        raise ValueError("expected one result, got %d" % len(rows))
    samples = []
    phases = []
    cycles = collections.Counter()
    for row in rows:
        if len(row) != (11 if test == "m" else 10):
            raise ValueError("invalid result column count")
        numeric = row[1:] if single else row[2:]
        values = [float(field) for field in numeric]
        if not all(math.isfinite(value) for value in values):
            raise ValueError("non-finite result")
        if single:
            # Duration or threads, operations/s, mean and end RSS, plus
            # peak RSS for the single-threaded test.
            if min(values[:4]) <= 0 or (test == "p" and values[4] <= 0):
                raise ValueError("missing RSS, duration, threads or throughput")
            if test == "m" and values[0] != 8:
                raise ValueError("expected eight threads")
            start = 6 if test == "p" else 5
            p99, p999, longest = values[start:start + 3]
            if min(values) < 0 or not p99 <= p999 <= longest + 0.05:
                raise ValueError("negative metric or inconsistent latency")
            return values
        phase = row[1]
        if not phases or phases[-1] != phase:
            phases.append(phase)
        if int(row[2]) != cycles[phase]:
            raise ValueError("missing or duplicate cycle in " + phase)
        cycles[phase] += 1
        if values[2] <= 0:
            raise ValueError("missing RSS before reuse")
        resident = values[6]
        if resident == -1:
            continue  # mincore could not measure this cycle
        if not 0 <= resident <= 100:
            raise ValueError("invalid resident percentage")
        if phase == "slow":
            samples.append(resident)
    if phases != ["fast1", "slow", "fast2"] or not samples:
        raise ValueError("incorrect phases or no usable slow sample")
    return samples


logs = collections.defaultdict(list)
configs = None
for line in Path(sys.argv[1]).read_text().splitlines():
    if line.startswith("configurations:"):
        if configs is not None:
            sys.exit("duplicate configuration list")
        configs = line.split()[1:]
        continue
    fields = line.split(" ", 3)
    if len(fields) == 4 and fields[0].isdigit():
        logs[tuple(fields[:3])].append(fields[3])

required = {"libc", "trim-1s", "hy1", "hy5", "mmap64k"}
counted = any(line.startswith("results ") for log in logs.values() for line in log)
if configs is None:
    if counted:
        sys.exit("missing configuration list")
    # Older compare.sh wrote the list only to stderr.
    configs = list(dict.fromkeys(config for _, _, config in logs))
    print("Legacy log: optional allocators inferred from the runs.", file=sys.stderr)
if required - set(configs):
    sys.exit("missing configurations: " + ", ".join(sorted(required - set(configs))))
if len(set(configs)) != len(configs):
    sys.exit("duplicate configuration")

plan = []
for i in ("1", "2", "3"):
    tests = ("p",) if i == "3" else ("p", "l", "a", "m")
    plan.extend((i, t, c) for t in tests for c in configs)
unexpected = set(logs) - set(plan)
if unexpected:
    sys.exit("unexpected runs: %s" % sorted(unexpected))

P, M = collections.defaultdict(list), collections.defaultdict(list)
L = collections.defaultdict(lambda: collections.defaultdict(list))
bad = []
for key in plan:
    i, test, config = key
    try:
        values = results(test, config, logs[key], counted)
    except ValueError as error:
        bad.append((key, str(error)))
        continue
    if test == "p":
        P[test, config].append(values)
    elif test == "m":
        M[test, config].append(values)
    else:
        L[test, config]["res"].extend(values)
        L[test, config]["run" + i] = values
print("%d planned runs, %d bad %s" % (len(plan), len(bad), bad))
if bad:
    sys.exit(1)

med = lambda v: st.median(v) if v else float("nan")
col = lambda v, j: [x[j] for x in v]
print("\npeak-then-steady: steady MiB, end MiB, ops/s k, minor faults M,"
      " p99 us, p99.9 us, max ms")
for c in configs:
    v = P[("p", c)]
    if v:
        print("  %-9s %6.0f %6.0f %6.0f %6.2f %5.1f %6.1f %7.1f  n=%d"
              % (c, med(col(v, 2)), med(col(v, 3)), med(col(v, 1)) / 1000,
                 med(col(v, 5)) / 1e6, med(col(v, 6)), med(col(v, 7)),
                 med(col(v, 8)) / 1000, len(v)))
for t, name in (("l", "learning-phases, fast 20 ms"),
                ("a", "learning-phases, fast 300 ms")):
    print("\n%s: slow resident %%, and per run" % name)
    for c in configs:
        d = L[(t, c)]
        if d["res"]:
            runs = " ".join("%.1f" % med(d[r]) for r in sorted(d)
                            if r.startswith("run"))
            print("  %-9s %5.1f   %s" % (c, med(d["res"]), runs))
print("\nmany-arenas: ops/s k, steady MiB, end MiB, minor faults M,"
      " p99 us, p99.9 us, max ms")
for c in configs:
    v = M[("m", c)]
    if v:
        print("  %-9s %6.0f %6.0f %6.0f %6.2f %5.1f %6.1f %7.1f  n=%d"
              % (c, med(col(v, 1)) / 1000, med(col(v, 2)), med(col(v, 3)),
                 med(col(v, 4)) / 1e6, med(col(v, 5)), med(col(v, 6)),
                 med(col(v, 7)) / 1000, len(v)))

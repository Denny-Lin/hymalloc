# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Print the medians of the output of compare.sh, after checking that
# every run of every configuration in it ended with status 0, that the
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
import statistics as st
import sys

lines = open(sys.argv[1]).read().split("\n")
exitc, banner = {}, collections.Counter()
P, M = collections.defaultdict(list), collections.defaultdict(list)
L = collections.defaultdict(lambda: collections.defaultdict(list))
phases = collections.defaultdict(set)
configs = []
for line in lines:
    p = line.split(" ", 3)
    if len(p) < 4 or not p[0].isdigit():
        continue
    k = tuple(p[:3])
    rest = p[3]
    f = rest.split(",")
    if k[2] not in configs:
        configs.append(k[2])
    if rest.startswith("exit "):
        exitc[k] = int(rest[5:])
    elif rest.startswith("hymalloc ") and "release budget" in rest:
        if ("1.0%" if k[2] == "hy1" else "5.0%") in rest:
            banner[k] += 1
    elif k[1] == "p" and f[0] == "run" and len(f) == 10:
        P[k[1:]].append([float(x) for x in f[1:]])
    elif k[1] == "m" and f[0] == "run" and len(f) == 11:
        M[k[1:]].append([float(x) for x in f[1:]])
    elif k[1] in "la" and f[0] == "run" and len(f) == 10:
        phases[k].add(f[1])
        d = L[k[1:]]
        if f[1] == "slow" and float(f[8]) >= 0:
            d["res"].append(float(f[8]))
            d["run" + k[0]].append(float(f[8]))

plan = []
for i in ("1", "2", "3"):
    plan += [(i, "p", c) for c in configs]
    if i != "3":
        plan += [(i, t, c) for c in configs for t in "lam"]
# Not checked yet, to add in the next version: that each planned run
# printed its result line, and that every configuration of compare.sh
# is in the output.  A run that ended with status 0 and printed its
# banner but no result passes, and a configuration missing from the
# output is not planned, as configs come from the output.
bad = []
for k in plan:
    why = []
    if exitc.get(k) != 0:
        why.append("exit %s" % exitc.get(k))
    if k[2] in ("hy1", "hy5") and banner[k] != 1:
        why.append("no banner")
    if k[1] in "la" and {"fast1", "slow", "fast2"} - phases[k]:
        why.append("missing phases")
    if why:
        bad.append((k, why))
print("%d planned runs, %d bad %s" % (len(plan), len(bad), bad))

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

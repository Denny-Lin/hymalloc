# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""combine.py [--taken PERCENT] REFERENCE ARM FOLDER...: put together what
run.py or calls.py printed on several machines, each with its files output and
errors in one FOLDER.  Lower is better.  The first number is the median of
REFERENCE in seconds.

The rounds of one machine are not independent of each other: they share its
CPU, its memory and its neighbors.  So each machine counts once, with the
median of its rounds, and the 95% interval is that of the mean of the
machines (Student's t).  "one" is the spread of the machines: the interval
of a single machine would be about twice that.  The last numbers are the
machines, in the order of the folders.

A difference of less than 1%, or 10% for p99 and above, does not matter to
programs; the 10% is an estimate.  BETTER and WORSE are not less than that and
their interval does not contain 0, which also happens by chance, but in less
than 1 of 20 lines of equal libraries.  "tie": the whole interval is within the
limit.  All others are unclear: that does not mean equal.  "clock": on one of
the machines both libraries are below 10 steps of its clock, where a difference
can look much smaller or larger than it is.  "all" is the mean of the programs
of run.py that have a line of their own.

--taken leaves out every round of a program in which the host took more than
PERCENT of the busy time of one of the runs, for all libraries alike."""
import csv
import sys
from math import exp, isfinite, log, sqrt
from pathlib import Path
from statistics import mean, median, stdev

# 97.5% of Student's t with 1, 2, ... degrees of freedom.
T975 = [12.706, 4.303, 3.182, 2.776, 2.571, 2.447, 2.365, 2.306, 2.262, 2.228,
        2.201, 2.179, 2.160, 2.145, 2.131, 2.120, 2.110, 2.101, 2.093, 2.086]


def read(folder, limit):
    """The logarithms of ARM / REFERENCE by program and round, the number of
    rounds left out, if the host tells what it takes, the times of REFERENCE
    and of ARM by program, and the step of the clock in seconds."""
    lines = (Path(folder) / 'output').read_text().splitlines()
    assert lines[-1] == 'finished 0', f'{folder} did not finish'
    time, bad, seen, base, other, step = {}, set(), False, {}, {}, 0
    for x in csv.DictReader(lines[:-1]):
        key = x['round'], x['test'], x['arm']
        assert key not in time, f'{folder}: duplicate {key}'
        value = float(x['time_s'])
        assert isfinite(value) and value > 0, f'{folder}: bad time for {key}'
        time[key] = value
    rounds = {r for r, _, _ in time}
    tests = {test for _, test, _ in time}
    arms = {name for _, _, name in time}
    assert rounds and {ref, arm} <= arms, f'{folder}: empty or missing library'
    assert {int(r) for r in rounds} == set(range(1, len(rounds) + 1)), (
        f'{folder}: missing round')
    assert len(time) == len(rounds) * len(tests) * len(arms), (
        f'{folder}: incomplete rounds, tests, or libraries')
    for line in (Path(folder) / 'errors').read_text().splitlines():
        x = line.split(',')
        if x[0] == 'clock':
            step = int(x[1]) / 1e9
        if x[0] == 'huge':
            seen = seen or float(x[6]) > 0
            if limit is not None and float(x[6]) > limit:
                bad.add((x[1], x[2]))
    result = {}
    for r, test, name in time:
        if name == ref:
            kept = result.setdefault(test, {})
            base.setdefault(test, []).append(time[r, test, ref])
            other.setdefault(test, []).append(time[r, test, arm])
            if (r, test) not in bad:
                kept[r] = log(time[r, test, arm] / time[r, test, ref])
    return result, len(bad), seen, base, other, step


def percent(x):
    return 100 * (exp(x) - 1)


def line(name, values, reference=None, coarse=False):
    m = len(values)
    s = stdev(values)
    half = T975[m - 2] * s / sqrt(m)
    lo, hi = percent(mean(values) - half), percent(mean(values) + half)
    middle = percent(mean(values))
    limit = 10 if ' p99' in name else 1
    if coarse:
        word = 'clock'
    elif (lo > 0 or hi < 0) and abs(middle) >= limit:
        word = 'BETTER' if hi < 0 else 'WORSE'
    elif lo > -limit and hi < limit:
        word = 'tie'
    else:
        word = 'unclear'
    value = f'{reference:9.3g}' if reference is not None else ' ' * 9
    print(f'  {name:19} {value} {middle:+7.2f}% [{lo:+7.2f},{hi:+7.2f}]  '
          f'one {percent(s):5.2f}%  {word:7}',
          *(f'{percent(v):+.1f}' for v in values))


args = sys.argv[1:]
limit = None
if args[0] == '--taken':
    limit = float(args[1])
    args = args[2:]
ref, arm, *folders = args
assert 2 <= len(folders) <= len(T975) + 1, 'needs 2 to 21 machines'
machines = [read(f, limit) for f in folders]
tests = list(machines[0][0])
assert all(set(m[0]) == set(tests) for m in machines), 'machines differ in tests'
print(f'{arm} against {ref}: {len(folders)} machines, '
      f'{sum(m[1] for m in machines)} rounds of a program left out')
if limit is not None and not any(m[2] for m in machines):
    print('  no run shows time taken by the host; it may not tell')
centers = {}
for t in tests:
    centers[t] = [median(m[0][t].values()) for m in machines if m[0][t]]
    if len(centers[t]) == len(machines):
        coarse = ' p99' in t and any(
            max(median(m[3][t]), median(m[4][t])) < 10 * m[5] for m in machines)
        line(t, centers[t], median(median(m[3][t]) for m in machines), coarse)
    else:
        print(f'  {t:19} too few rounds left')
whole = [t for t in tests if len(centers[t]) == len(machines)]
if whole and not any(t.endswith(' pair') for t in tests):
    line('all', [mean(centers[t][i] for t in whole)
                 for i in range(len(machines))])

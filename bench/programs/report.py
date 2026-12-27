# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""report.py OUTPUT ERRORS REFERENCE: what run.py printed, as the change of
every library against REFERENCE in the same round.  Lower is better.  A
change is confirmed if the 95% interval of the median excludes 0 and 10 of
12 rounds agree.  Of equal libraries, about 1 in 30 is confirmed by chance,
so compare two runs with different seeds.  "all" is the geometric mean of the programs."""
import csv
import random
import sys
from math import exp, log
from statistics import median

text = open(sys.argv[1]).read().splitlines()
assert text[-1] == 'finished 0', 'the run did not finish'
errors, ref = open(sys.argv[2]).read().splitlines(), sys.argv[3]
rows = list(csv.DictReader(text[:-1]))
rounds = sorted({int(x['round']) for x in rows})
tests = list(dict.fromkeys(x['test'] for x in rows))
arms = list(dict.fromkeys(x['arm'] for x in rows))
data = {(int(x['round']), x['test'], x['arm']): x for x in rows}
assert len(data) == len(rows) == len(rounds) * len(tests) * len(arms)


def judge(q):
    rng = random.Random(1)
    s = sorted(median(rng.choices(q, k=len(q))) for _ in range(2000))
    lo, hi = sum(z < 0 for z in q), sum(z > 0 for z in q)
    ok = len(q) >= 12 and (s[50] > 0 or s[1949] < 0) \
        and max(lo, hi) >= len(q) * 10 / 12
    word = ('BETTER' if lo > hi else 'WORSE') if ok else ''
    return (f'{median(q):+7.1f}% [{s[50]:+6.1f},{s[1949]:+6.1f}] '
            f'{lo:2}/{hi:<2} {word}')


runs = [line.split(',') for line in errors if line.startswith('huge,')]
taken = sorted(float(x[6]) for x in runs)
print(f'{len(rounds)} rounds; time taken by the host: median '
      f'{median(taken):.2f}%, most {taken[-1]:.2f}%')
for key in ('time_s', 'max_rss_kb'):
    for arm in arms:
        if arm == ref:
            continue
        print(f'\n{key}: {arm} against {ref}')
        ratio = {t: [float(data[r, t, arm][key]) / float(data[r, t, ref][key])
                     for r in rounds] for t in tests}
        for t in tests:
            a, b = (median(float(data[r, t, x][key]) for r in rounds)
                    for x in (ref, arm))
            print(f'  {t:15} {a:10.4g} {b:10.4g} '
                  f'{judge([100 * (x - 1) for x in ratio[t]])}'.rstrip())
        mean = [100 * (exp(sum(log(ratio[t][i]) for t in tests)
                           / len(tests)) - 1) for i in range(len(rounds))]
        print(f'  {"all":15} {"":10} {"":10} {judge(mean)}'.rstrip())
print('\nhuge pages given / asked for but none free, sums of all rounds')
for t in tests:
    print(f'  {t:15}', *(f'{a} ' + '/'.join(
        str(sum(int(x[k]) for x in runs if x[2:4] == [t, a]))
        for k in (4, 5)) for a in arms), sep='  ')

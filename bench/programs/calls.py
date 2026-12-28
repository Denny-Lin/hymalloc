# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""calls.py BIN ROUNDS SEED NAME=LIBRARY...

Run the loads of calls.c, one after the other, with each library, in random
order in odd rounds and the reverse of that in the next.  Prints lines that
combine.py reads.  Each load has one line for the time per pair of calls of
all threads together, and one for each of p99, p99.9 and p99.99 of malloc and
of free, all in seconds, so that lower is better.  A time below 20 ns, an
estimate of what reading the clock takes, counts as 20 ns.  "mapped" is the
load "large" with a fixed limit from which on every block has a mapping of its
own; most programs do not set it.  These two have too few calls for p99.9.
p99.99 also has calls that an interrupt of the system hit.  A run takes 1.3
seconds: what the library does once a minute, or after a long idle time, is
not measured.  On stderr: the step of the clock in ns.
HYMALLOC_BENCH_BUDGET selects 10 (1%, the default) or 50 (5%)."""
import os
import random
import subprocess
import sys

binary = os.path.join(os.path.abspath(sys.argv[1]), 'calls')
rounds, seed = map(int, sys.argv[2:4])
arms = [a.split('=', 1) for a in sys.argv[4:]]
arms = [(name, os.path.abspath(lib)) for name, lib in arms]
budget = os.environ.get('HYMALLOC_BENCH_BUDGET', '10')
assert budget in ('10', '50'), f'unsupported release budget: {budget}'
banner = f'release budget {int(budget) / 10:.1f}%'
loads = [('tiny', 1), ('tiny', 4), ('mix', 1), ('mix', 4), ('burst', 1),
         ('burst', 4), ('peak', 1), ('peak', 4), ('cross', 4), ('large', 1),
         ('large', 4), ('mapped', 1), ('mapped', 4)]
values = [f'{f} {q}' for f in ('malloc', 'free')
          for q in ('p99', 'p99.9', 'p99.99')]

p = subprocess.run([binary, 'clock', '1', '1'], capture_output=True, text=True,
                   check=True)
print(f'clock,{int(p.stdout)}', file=sys.stderr, flush=True)
rng = random.Random(seed)
order = {}
print('round,test,arm,time_s', flush=True)
for r in range(1, rounds + 1):
    for load in loads:
        order[load] = rng.sample(arms, len(arms)) if r % 2 \
            else order[load][::-1]
        mapped = load[0] == 'mapped'
        tunables = f'glibc.malloc.trim_overhead={budget}' \
            + (':glibc.malloc.mmap_threshold=131072' if mapped else '')
        for name, lib in order[load]:
            p = subprocess.run(
                [binary, 'large' if mapped else load[0], str(load[1]),
                 str(seed * 1000 + r)],
                capture_output=True, text=True, check=True,
                env={'LD_PRELOAD': lib, 'HYMALLOC_VERBOSE': '1',
                     'GLIBC_TUNABLES': tunables})
            assert p.stderr.count(banner) == 1, (banner, p.stderr[:300])
            rate, *times = map(float, p.stdout.split())
            assert len(times) == len(values)
            test = f'{load[0]}{load[1]}'
            print(f'{r},{test} pair,{name},{1 / rate:.6g}')
            for v, t in zip(values, times):
                if load[0] in ('large', 'mapped') and 'p99.9' in v:
                    continue
                print(f'{r},{test} {v},{name},{max(t, 20) / 1e9:.6g}')
            print(end='', flush=True)
print('finished 0', flush=True)

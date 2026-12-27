# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""blocks.py BINARY ROUNDS SEED NAME=LIBRARY...

Run the loads of blocks.c with each library, in random order in odd rounds and
the reverse of that in the next.  Prints lines that combine.py reads, and on
stderr the median memory, page faults and huge pages of each.  "fixed" is the
load "fill" with a fixed limit from which on every block has a mapping of its
own; most programs do not set it, and blocks above 32 MiB always have one."""
import os
import random
import subprocess
import sys
from statistics import median

M = 1 << 20
binary = os.path.abspath(sys.argv[1])
rounds, seed = map(int, sys.argv[2:4])
arms = [a.split('=', 1) for a in sys.argv[4:]]
arms = [(name, os.path.abspath(lib)) for name, lib in arms]
# 8000000: 1000 rows and columns of double.  33177600: a picture of 3840 x 2160.
loads = [('fill', 4 * M, 64, 1), ('fill', 8000000, 32, 1),
         ('fill', 33177600, 1, 40), ('fill', 40 * M, 1, 20),
         ('fill', 100 * M, 1, 8), ('fixed', 4 * M, 8, 10),
         ('fixed', 8000000, 8, 5), ('fixed', 33177600, 1, 20)]
loads += [('sum', 4 * M, n, 128 // n) for n in (2, 4, 8, 16, 32, 64, 128)]
loads += [('sum', 8000000, n, 64 // n) for n in (8, 32, 64)]
loads += [('sum', 40 * M, 8, 1), ('random', 4 * M, 8, 30),
          ('random', 4 * M, 64, 30), ('random', 8000000, 32, 30)]
rng = random.Random(seed)
order, more = {}, {}
print('round,test,arm,time_s', flush=True)
for r in range(1, rounds + 1):
    for load in loads:
        order[load] = rng.sample(arms, len(arms)) if r % 2 \
            else order[load][::-1]
        kind, size, count, times = load
        env = {'HYMALLOC_VERBOSE': '1',
               'GLIBC_TUNABLES': 'glibc.malloc.trim_overhead=10'
               + (':glibc.malloc.mmap_threshold=131072' if kind == 'fixed'
                  else '')}
        for name, lib in order[load]:
            p = subprocess.run(
                [binary, 'fill' if kind == 'fixed' else kind, str(size),
                 str(count), str(times)], capture_output=True, text=True,
                check=True, env=env | {'LD_PRELOAD': lib})
            assert p.stderr.count('release budget 1.0%') == 1, p.stderr[:300]
            seconds, *rest = p.stdout.split()
            test = f'{kind} {size / M:.3g}M*{count}'
            print(f'{r},{test},{name},{seconds}', flush=True)
            more.setdefault((test, name), []).append(list(map(int, rest)))
print('finished 0', flush=True)
for (test, name), v in more.items():
    rss, faults, huge = (median(x) for x in zip(*v))
    print(f'memory,{test},{name},{rss / 1024:.1f} MiB,{faults:.0f} faults,'
          f'{huge / 1024:.0f} MiB huge', file=sys.stderr)

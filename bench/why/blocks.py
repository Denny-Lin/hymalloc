# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""blocks.py BINARY ROUNDS SEED NAME=LIBRARY...

Run the loads of blocks.c with each library, in random order in odd rounds and
the reverse of that in the next.  Prints lines that combine.py reads, and on
stderr the median memory, page faults and huge pages of each.  "fixed" is the
load "fill" with a fixed limit from which on every block has a mapping of its
own, and "part" and "quarter" have it too; most programs do not set it, and blocks
above 32 MiB always have one."""
import math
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
if not arms or len({name for name, _ in arms}) != len(arms) or rounds < 1:
    sys.exit('need positive rounds and distinct library names')
# 8000000: 1000 rows and columns of double.  33177600: a picture of 3840 x 2160.
loads = [('fill', 4 * M, 64, 1), ('fill', 8000000, 32, 1),
         ('fill', 33177600, 1, 40), ('fill', 40 * M, 1, 20),
         ('fixed', 4 * M, 8, 10), ('fixed', 4 * M, 64, 2),
         ('fixed', 3 * M + M // 10, 64, 2),
         ('part', 4 * M, 64, 10), ('quarter', 4 * M, 64, 2),
         ('grow', 4 * M, 16, 3)]
# Two reads and one write per word.  Each load transfers 768 MiB.
loads += [('triad', 4 * M, count, 192 // count) for count in (3, 24, 96)]
# Each reads about 512 MiB.
loads += [('sum', size, n, max(1, round(512 * M / size / n)))
          for size, n in [(4 * M, 8), (4 * M, 16), (4 * M, 32), (4 * M, 64),
                          (4 * M, 128), (8000000, 8), (8000000, 16),
                          (8000000, 32), (8000000, 64), (2 * M, 32),
                          (5 * M, 32), (6000000, 32), (10 * M, 32),
                          (12 * M, 32), (16 * M, 32), (40 * M, 8)]]
loads += [('random', 4 * M, 8, 30), ('random', 4 * M, 64, 30),
          ('random', 8000000, 32, 30)]
rng = random.Random(seed)
order, more = {}, {}
print('round,test,arm,time_s,max_rss_kb,process_minflt,first_huge_kb,first_anon_kb',
      flush=True)
for r in range(1, rounds + 1):
    for load in loads:
        order[load] = rng.sample(arms, len(arms)) if r % 2 \
            else order[load][::-1]
        kind, size, count, times = load
        env = {'HYMALLOC_VERBOSE': '1',
               'GLIBC_TUNABLES': 'glibc.malloc.trim_overhead=10'
               + (':glibc.malloc.mmap_threshold=131072'
                  if kind in ('fixed', 'part', 'quarter') else '')}
        for name, lib in order[load]:
            p = subprocess.run(
                [binary, 'fill' if kind == 'fixed' else kind, str(size),
                 str(count), str(times)], capture_output=True, text=True,
                check=True, env=env | {'LD_PRELOAD': lib})
            if 'ERROR: ld.so' in p.stderr or p.stderr.count('release budget 1.0%') != 1:
                sys.exit(f'{name}: {p.stderr[:300]}')
            seconds, rss, faults, huge, anon = p.stdout.split()
            if not math.isfinite(float(seconds)) or float(seconds) <= 0:
                sys.exit(f'{load}: bad time for {name}: {seconds}')
            data = int(rss), int(faults), int(huge), int(anon)
            if int(rss) <= 0 or (kind != 'grow' and min(int(anon), int(huge)) < 0):
                sys.exit(f'{load}: missing memory reading for {name}')
            test = f'{kind} {size / M:.3g}M*{count}'
            for line in p.stderr.splitlines():
                if line.startswith('counter,'):
                    print(f'counter,{r},{test},{name},{line[8:]}',
                          file=sys.stderr, flush=True)
            print(r, test, name, seconds, *data, sep=',', flush=True)
            more.setdefault((test, name), []).append(data)
if len(more) != len(loads) * len(arms):
    sys.exit('missing or duplicate block tests')
for (test, name), v in more.items():
    if len(v) != rounds:
        sys.exit(f'{test}: got {len(v)} rounds for {name}')
    rss, faults, huge, anon = (median(x) for x in zip(*v))
    print(f'memory,{test},{name},{rss / 1024:.1f} MiB,{faults:.0f} process faults,'
          + (f'{huge / 1024:.0f} MiB huge at first' if huge >= 0 else 'huge not known')
          + (f',{anon / 1024:.1f} MiB anonymous at first' if anon >= 0 else ''),
          file=sys.stderr)
print('finished 0', flush=True)

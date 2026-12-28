# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""run.py SOURCE BIN ROUNDS SEED THREADS NAME=LIBRARY...

Run the programs that build.sh built, one after the other, with each
library.  Prints one CSV line per run.  The order of the libraries is
random in odd rounds and the reverse of that in the next.  Every run has
to report the library itself.  Give a library twice, with two names, to
see how much two equal versions differ on this machine.

On stderr: the memory joined before each round, and for each run the huge
pages that it got, how often there was none free, and the share of the
time that the host took from the CPUs while they had work.  A host that
does not tell shows 0.  TESTS in the environment
names the programs to run, separated by commas; all of them if it is
empty. HYMALLOC_BENCH_BUDGET selects 10 (1%, the default) or 50 (5%)."""
import os
import random
import re
import subprocess
import sys

source, binaries = map(os.path.abspath, sys.argv[1:3])
rounds, seed, n = map(int, sys.argv[3:6])
arms = [a.split('=', 1) for a in sys.argv[6:]]
arms = [(name, os.path.abspath(lib)) for name, lib in arms]
output = os.path.join(binaries, 'output')
budget = os.environ.get('HYMALLOC_BENCH_BUDGET', '10')
assert budget in ('10', '50'), f'unsupported release budget: {budget}'
banner = f'release budget {int(budget) / 10:.1f}%'

# As bench.sh of mimalloc-bench runs them.
tests = {
    'cfrac': 'cfrac 17545186520507317056371138836327483792789528',
    'espresso': f'espresso {source}/espresso/largest.espresso',
    'barnes': 'barnes',
    'larsonN': f'larson 5 8 1000 5000 100 4141 {n}',
    'larsonN-sized': f'larson-sized 5 8 1000 5000 100 4141 {n}',
    'alloc-test1': 'alloc-test 1',
    'alloc-testN': f'alloc-test {n}',
    'xmalloc-testN': f'xmalloc-test -w {n} -t 5 -s 64',
    'cache-scratch1': f'cache-scratch 1 1000 1 2000000 {n}',
    'cache-scratchN': f'cache-scratch {n} 1000 1 2000000 {n}',
    'cache-thrash1': f'cache-thrash 1 1000 1 2000000 {n}',
    'cache-thrashN': f'cache-thrash {n} 1000 1 2000000 {n}',
    'malloc-large': 'malloc-large',
    'mstressN': f'mstress {n} 50 25',
    'rptestN': f'rptest {n} 0 1 2 500 1000 100 8 16000',
}
# These run for a fixed time and print how fast they were.
own_time = {
    'larsonN': r'relative time: ([\d.]+)s',
    'larsonN-sized': r'relative time: ([\d.]+)s',
    'xmalloc-testN': r'rtime: ([\d.]+),',
    'rptestN': r'\.\.\.(\d+) memory ops/CPU second',
}
only = [t for t in os.environ.get('TESTS', '').split(',') if t]
assert all(t in tests for t in only), only


def huge():
    v = dict(line.split() for line in open('/proc/vmstat'))
    return int(v['thp_fault_alloc']), int(v['thp_fault_fallback'])


def cpu():
    v = [int(x) for x in open('/proc/stat').readline().split()[1:9]]
    return v[7], sum(v) - v[3] - v[4]  # taken by the host, all but idle


def run(test, lib):
    prog, *args = tests[test].split()
    stdin = f'{source}/barnes/input' if test == 'barnes' else '/dev/null'
    p = subprocess.run(
        [f'{binaries}/one', lib, f'glibc.malloc.trim_overhead={budget}', stdin,
         output, f'{binaries}/{prog}', *args],
        capture_output=True, text=True, check=True)
    out = open(output, errors='replace').read()
    sec, rss, used, faults, status = p.stdout.split()
    assert status == '0', (test, lib, status, out[-500:])
    assert 'ERROR: ld.so' not in out, (test, lib, out[:300])
    assert out.count(banner) == 1, (test, lib, banner, out[:300])
    if test not in own_time:
        return sec, sec, rss, used, faults
    m = re.findall(own_time[test], out)
    assert len(m) == 1, (test, lib, out[-500:])
    # bench.sh turns the speed of rptest into a time in the same way.
    t = f'{2e6 / int(m[0]):.6f}' if test == 'rptestN' else m[0]
    return t, sec, rss, used, faults


for _, lib in arms:  # not counted: brings the files into memory
    for test in ['cfrac', 'espresso', 'barnes'] + only:
        run(test, lib)
if only:
    tests = {t: tests[t] for t in only}
rng = random.Random(seed)
order = {}
print('round,test,arm,time_s,elapsed_s,max_rss_kb,cpu_s,minflt', flush=True)
for r in range(1, rounds + 1):
    p = subprocess.run([f'{binaries}/prep', '600'], capture_output=True,
                       text=True, check=True)
    print(f'prep,{r}', p.stdout.strip(), file=sys.stderr, flush=True)
    for test in tests:
        order[test] = rng.sample(arms, len(arms)) if r % 2 \
            else order[test][::-1]
        for name, lib in order[test]:
            h, c = huge(), cpu()
            result = run(test, lib)
            h2, c2 = huge(), cpu()
            print(r, test, name, *result, sep=',', flush=True)
            taken = 100 * (c2[0] - c[0]) / max(c2[1] - c[1], 1)
            print('huge', r, test, name, h2[0] - h[0], h2[1] - h[1],
                  f'{taken:.2f}', sep=',', file=sys.stderr, flush=True)
print('finished 0', flush=True)

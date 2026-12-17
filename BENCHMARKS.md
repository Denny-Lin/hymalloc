# hymalloc v0.3.0-rc.2 benchmarks

[Summary](README.md#performance) · [144 runs](bench/results/v0.3.0-rc.2.csv) · [Earlier RC1 comparison with other allocators](https://github.com/Denny-Lin/hymalloc/blob/v0.3.0-rc.1/BENCHMARKS.md)

## Comparing RC1 and RC2

The tests ran sequentially on a single ARM64 Linux VM on Apple M5
with 4 KiB pages. Each process had a 2 GiB memory limit and no swap.
Each round ran both versions at 1% and 5% in separate processes. The
order was shuffled for odd rounds and reversed for the next round.
RC1 used the published ARM64 library. RC2 was measured before the
version bump. The only differences in the packaged library are two
version strings and the GNU build ID.

Each pair frees one block, selects a size, allocates a block and writes
to it. The tables report the median of each metric over six runs,
except for the last column, which gives the largest observed value
across all six. Mean RSS covers the working periods after the peaks.
A lower RSS can come at the cost of more page faults on reuse.

## Two peaks

The process keeps every sixteenth object from each nominal 1 GiB
peak. After each peak it runs for six seconds with a nominal 64 MiB
working set. The test times every pair and samples RSS about every
10 ms. It had four logical CPUs available.

| Version | Mean RSS (MiB) | Pairs/s | p99.9 (µs) | Median max (ms) | Largest max (ms) |
| --- | ---: | ---: | ---: | ---: | ---: |
| RC1, 1% | 250.9 | 1102k | 7.18 | 1.78 | 2.69 |
| RC2, 1% | 237.8 | 1103k | 6.98 | 1.67 | 1.84 |
| RC1, 5% | 207.8 | 1077k | 11.52 | 1.80 | 1.85 |
| RC2, 5% | 157.2 | 1084k | 7.62 | 1.69 | 1.91 |

Across six runs, the count of pairs taking at least 1 ms fell from
196 to 10 at 1% and from 229 to 8 at 5%. Results depend on the time
between peaks. In a separate test with eight peaks and 5.9 seconds
of work after each peak, the median of the six runs' mean RSS at 5%
rose from 168.1 MiB to 178.2 MiB.

## Eight threads

Each worker has a nominal 96 MiB peak and an 8 MiB working set, then
runs for five seconds. Timing one pair in sixteen can miss long pauses.
Changing the CPU count changes contention on this VM.

| CPUs | Version | Mean RSS (MiB) | Pairs/s | p99.9 (µs) | Largest sampled max (ms) |
| ---: | --- | ---: | ---: | ---: | ---: |
| 1 | RC1, 1% | 263.0 | 2128k | 4.64 | 30.01 |
| 1 | RC2, 1% | 163.1 | 2133k | 4.81 | 41.01 |
| 1 | RC1, 5% | 259.0 | 2128k | 4.87 | 53.92 |
| 1 | RC2, 5% | 139.9 | 2116k | 5.46 | 31.02 |
| 4 | RC1, 1% | 255.1 | 3183k | 13.41 | 12.01 |
| 4 | RC2, 1% | 159.6 | 3214k | 11.23 | 9.04 |
| 4 | RC1, 5% | 253.8 | 3161k | 16.42 | 9.04 |
| 4 | RC2, 5% | 140.0 | 3223k | 11.98 | 12.02 |
| 8 | RC1, 1% | 256.6 | 3246k | 25.50 | 11.91 |
| 8 | RC2, 1% | 164.6 | 3251k | 25.16 | 9.90 |
| 8 | RC1, 5% | 253.0 | 3240k | 28.75 | 1.80 |
| 8 | RC2, 5% | 139.8 | 3253k | 25.54 | 44.90 |

One RC2 pair took 44.90 ms on eight CPUs at 5%. Eight additional
runs with the same seed and sampling method had a maximum of 6.64 ms.
The original cause remains unknown. Neither the percentiles nor the
observed maxima bound the latency of future requests.

## Reuse after a pause

Each process frees 256 blocks of 120 KiB, waits, then allocates and
writes 30 MiB again. The wait changes from 300 ms to 1.5 s and back
to 300 ms. Each phase lasts at least four seconds. During each wait a
68 KiB allocation is freed and replaced about every 10 ms, allowing
the allocator to scan. A completely idle process can behave differently.

The test samples interior pages with `mincore` about every 5 ms.
Resident percentage is the median of the mean percentage for each
of 36 long waits across 12 processes. Refill time is the median of
the same 36 waits. The final column counts waits with at least 90%
of the sampled pages gone in the last observation before reuse.

| Version | Idle pages resident | Refill (ms) | 90% gone at last check |
| --- | ---: | ---: | ---: |
| RC1, 1% | 72.8% | 10.76 | 23/36 |
| RC2, 1% | 49.8% | 11.21 | 36/36 |
| RC1, 5% | 1.40% | 11.35 | 36/36 |
| RC2, 5% | 1.65% | 11.67 | 35/36 |

## Repeating the tests

From a source checkout, compile the library and all three benchmarks.

```sh
make
mkdir -p build
for t in peak-then-steady many-arenas learning-phases; do
    cc -O2 -Wall -Wextra -Werror -pthread -o "build/$t" "bench/$t.c"
done
```

Run each test in a fresh process. These commands use the first seed
of the four-CPU runs and the default 1% budget.

```sh
lib="$PWD/libhymalloc.so"
LD_PRELOAD="$lib" HYMALLOC_VERBOSE=1 ./build/peak-then-steady -p 1024 -w 64 -s 6 -c 2 -r 310018
LD_PRELOAD="$lib" HYMALLOC_VERBOSE=1 ./build/many-arenas -n 8 -p 96 -w 8 -s 5 -r 310018
LD_PRELOAD="$lib" HYMALLOC_VERBOSE=1 ./build/learning-phases -f 300 -s 1500 -d 4
```

Use a clean allocator environment. Set
`GLIBC_TUNABLES=glibc.malloc.trim_overhead=50` for 5%. Repeat with
the other library and the same seed. The four-CPU runs used seeds
310018 through 310023. The one- and eight-CPU runs used 310038 through
310043. The idle test takes no seed. The measurement builds checked
the providers of malloc and free and recorded extra counts after the
timed section.

The CSV contains 24 peak runs, 72 threaded runs and 48 idle runs.
Vertical bars separate the three long waits within a process. A release
time of −1 means the test never saw 90% of the pages gone during that
wait. Blank fields do not apply to that test. For a longer comparison
with other allocators, see `scripts/compare.sh`.

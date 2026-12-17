# hymalloc v0.3.0-rc.1 benchmarks

[Summary](README.md#performance) · [Per-run data](bench/results/v0.3.0-rc.1.csv) · [v0.2.0 measurements](https://github.com/Denny-Lin/hymalloc/blob/v0.2.0/BENCHMARKS.md)

The release comparison used the packaged ARM64 library on Ubuntu 24.04
with glibc 2.39 and Linux 6.12.68 in a Docker VM on Apple M5. The
container had four logical CPUs, 2 GiB of memory and no swap. Each
configuration ran in its own process. The tests ran sequentially.
The durations and working sets differ from the v0.2.0 comparison.

## After a peak

Each run contains two peaks with a nominal 1 GiB per peak. The program
keeps every sixteenth object alive and works for six seconds after
each peak with a nominal 64 MiB working set. The sizes range from
1 KiB to 120 KiB. The targets determine the number of objects, so
actual sizes vary. Peak sizes use a separate random stream per cycle.

RSS is sampled about every 10 ms. The README uses mean RSS during the
two working periods. End RSS averages the two readings at their ends.
Minor faults cover both peaks and both working periods. The timer covers
each free, size choice, allocation and write, including a scheduled
`malloc_trim(0)` before the pair. Percentiles come from a histogram.
The maximum uses the elapsed time of the slowest pair.

| ID | End RSS (MiB) | Minor faults | p99 (µs) | p99.9 (µs) | Maximum per run (ms) | Pairs ≥2 ms, total |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `libc` | 1015.8 | 253367 | 3.00 | 7.54 | 1.54 / 1.80 / 1.61 | 0 |
| `trim-1s` | 136.5 | 497102 | 3.04 | 8.04 | 17.45 / 16.37 / 17.58 | 9 |
| `hy1` | 135.3 | 502245 | 3.08 | 8.12 | 4.67 / 52.74 / 3.56 | 8 |
| `hy5` | 134.3 | 690935 | 3.00 | 11.37 | 1.55 / 1.58 / 2.77 | 3 |
| `mmap64k` | 782.7 | 337590 | 3.00 | 10.29 | 1.02 / 1.21 / 3.12 | 1 |
| `jemalloc` | 544.4 | 386624 | 2.91 | 6.16 | 0.70 / 0.73 / 3.14 | 3 |
| `mimalloc` | 977.5 | 294512 | 3.16 | 7.00 | 6.29 / 4.87 / 5.37 | 5 |
| `mi-purge0` | 391.0 | 17760958 | 12.95 | 17.83 | 2.71 / 0.66 / 2.42 | 2 |
| `tcmalloc` | 1080.5 | 269808 | 2.87 | 6.12 | 21.11 / 0.07 / 2.68 | 5 |

Columns use the median of three runs except for the three maxima and
the combined count in the last column. At 1%, one pair took 52.74 ms.
The 32–64 ms histogram bucket confirms this single observation. Three
additional runs with the same seed and thread CPU timing around
batches of 64 pairs had maxima of 1.57, 1.62 and 1.67 ms. The cause
of the original delay is unknown. All three original runs remain in
the table. These timings cover the block operations and writes. Request latency
depends on the application.

## Eight threads

Each worker targets a 96 MiB peak and an 8 MiB working set, then
runs for five seconds. Faults cover the working period. Latency is
sampled on one pair in sixteen. The timer-based configuration trims
in a separate thread. Its pauses affect workers that wait on the
arena locks. Values are medians of two runs.

| ID | kpairs/s | Mean RSS (MiB) | End RSS (MiB) | Minor faults | p99 (µs) | p99.9 (µs) | Sampled max (ms) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `libc` | 2920 | 744.0 | 744.0 | 74.5 | 5.87 | 12.43 | 7.52 |
| `trim-1s` | 2836 | 262.7 | 139.4 | 28931.0 | 6.10 | 15.69 | 7.02 |
| `hy1` | 2836 | 256.2 | 134.2 | 117015.0 | 6.14 | 22.37 | 7.53 |
| `hy5` | 2844 | 253.9 | 132.4 | 247731.0 | 6.02 | 19.31 | 14.48 |
| `mmap64k` | 2837 | 397.1 | 397.2 | 64.0 | 5.98 | 11.66 | 9.99 |
| `jemalloc` | 2605 | 736.3 | 579.5 | 1765.5 | 6.48 | 12.27 | 10.56 |
| `mimalloc` | 2396 | 627.2 | 601.8 | 2670.5 | 6.64 | 11.69 | 6.02 |
| `mi-purge0` | 1509 | 286.5 | 286.9 | 21771994.5 | 17.73 | 25.10 | 9.03 |
| `tcmalloc` | 2534 | 730.0 | 718.3 | 2043.0 | 6.64 | 13.37 | 10.51 |

## Reuse after a pause

The program repeatedly frees 256 blocks of 120 KiB, waits, then
allocates and writes 30 MiB again. The wait changes from 300 ms to
1.5 s and back to 300 ms. Each phase lasts at least four seconds.
During each wait a 68 KiB allocation is freed and replaced about
every 10 ms, so the allocator gets opportunities to return memory.
A completely idle process can behave differently.

Every entry below is based on `mincore` samples of interior pages,
roughly 5 ms apart. Each wait contributes its mean resident percentage.
The two runs give six long waits per configuration. The 90% column
counts waits in which at least 90% of those pages were observed to be
gone before reuse. Refill time includes allocation and writing.

| ID | Run 1, resident % | Run 2, resident % | Median | 90% gone | Median refill (ms) |
| --- | ---: | ---: | ---: | ---: | ---: |
| `libc` | 100.0, 100.0, 100.0 | 100.0, 100.0, 100.0 | 100.0% | 0/6 | 3.42 |
| `trim-1s` | 48.2, 14.2, 47.3 | 48.8, 15.1, 47.7 | 47.5% | 6/6 | 9.37 |
| `hy1` | 51.3, 3.0, 3.5 | 61.1, 19.7, 2.8 | 11.6% | 6/6 | 9.46 |
| `hy5` | 1.2, 2.4, 18.7 | 1.6, 1.5, 1.6 | 1.6% | 6/6 | 9.81 |
| `mmap64k` | 0.0, 0.0, 0.0 | 0.0, 0.0, 0.0 | 0.0% | 6/6 | 9.87 |
| `jemalloc` | 91.5, 100.0, 100.0 | 100.0, 100.0, 95.3 | 100.0% | 0/6 | 3.39 |
| `mimalloc` | 100.0, 100.0, 100.0 | 100.0, 100.0, 100.0 | 100.0% | 0/6 | 2.90 |
| `mi-purge0` | 0.0, 0.0, 0.0 | 0.0, 0.0, 0.0 | 0.0% | 6/6 | 10.28 |
| `tcmalloc` | 100.0, 100.0, 100.0 | 100.0, 100.0, 100.0 | 100.0% | 0/6 | 2.58 |

The first long wait at 1% kept 51.3% and 61.1% resident in the two
runs. The third kept 3.5% and 2.8%. Both runs include the transition.
A small sample on one host cannot establish a typical production
latency or a worst-case bound.

## Repeating the tests

In the source tree, build the library and benchmarks.

```sh
make
mkdir -p build
for t in peak-then-steady many-arenas learning-phases; do
    cc -O2 -Wall -Wextra -Werror -pthread -o "build/$t" "bench/$t.c"
done
```

For one round of the default configuration, run

```sh
env LD_PRELOAD="$PWD/libhymalloc.so" HYMALLOC_VERBOSE=1 ./build/peak-then-steady -p 1024 -w 64 -s 6 -c 2 -r 2
env LD_PRELOAD="$PWD/libhymalloc.so" HYMALLOC_VERBOSE=1 ./build/many-arenas -n 8 -p 96 -w 8 -s 5
env LD_PRELOAD="$PWD/libhymalloc.so" HYMALLOC_VERBOSE=1 ./build/learning-phases -f 300 -s 1500 -d 4
```

Start with a clean allocator environment. Replace the environment
prefix or add the argument shown below for each configuration.

| ID | Library or setting |
| --- | --- |
| `libc` | System glibc without preloading |
| `trim-1s` | System glibc with `-t 1000` on each test |
| `hy1` | hymalloc with the default budget |
| `hy5` | hymalloc with `GLIBC_TUNABLES=glibc.malloc.trim_overhead=50` |
| `mmap64k` | System glibc with `MALLOC_MMAP_THRESHOLD_=65536` |
| `jemalloc` | Preload `libjemalloc.so.2`, jemalloc 5.3.0 |
| `mimalloc` | Preload mimalloc 3.7.1 with defaults |
| `mi-purge0` | Preload the same library with `MIMALLOC_PURGE_DELAY=0` |
| `tcmalloc` | Preload `libtcmalloc_minimal.so.4`, gperftools 2.15 |

For each test, the first round ran `hy1 libc mimalloc hy5 jemalloc
mmap64k tcmalloc mi-purge0 trim-1s`. Round two reversed that order.
Round three started at `hy5` and wrapped around, for the peak test only.
Peak seeds were 2, 3 and 4. The tests ran in the order shown above.

The release runs added checks after the timed work. They verified
the providers of both `malloc` and `free`, and recorded the peak
histogram counts. The CSV uses a vertical bar to separate consecutive
waits. A release time of −1 means the 90% threshold was never observed.
Blank fields do not apply to that test.

The mimalloc build used `cc -O3 -DNDEBUG -DMI_MALLOC_OVERRIDE -fPIC
-shared -Iinclude -o libmimalloc.so src/static.c -lpthread`. GCC
reported a warning in `mi_heap_profile_disable`. Both configurations
used that same build.

For longer runs, `sh scripts/compare.sh > out.txt` followed by
`python3 scripts/compare-summary.py out.txt` uses a different schedule
and also tests a 20 ms reuse interval. Set `MIMALLOC` to the full path
of a mimalloc shared library to include both of its settings.

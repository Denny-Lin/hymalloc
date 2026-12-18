# hymalloc 0.3.0 benchmarks

[Summary](README.md#performance) · [Paired measurements](bench/results/v0.3.0.csv) · [RC2 results](bench/results/v0.3.0-rc.2.csv) · [RC1 and other allocators](bench/results/v0.3.0-rc.1.csv)

The comparison uses the released RC2 ARM64 library and the 0.3.0
allocator before the version string changed. Both ran in an ARM64
Linux VM on Apple M5 with 4 KiB pages. Each benchmark container had
a 2 GiB memory limit with container swap disabled. The host had other activity.
The tables report medians by version unless noted. The percentages
in the thread table compare the two versions within each round
before taking the median.

## Returning a large idle block

After writing and freeing a single heap allocation of about 512 MiB,
the program waits 2.13 seconds. It then frees a separate 96 KiB block
repeatedly, with at least 2 ms from each return to the next call.
It checks residency with `mincore` after each call. When all 131,060
interior pages are gone, it immediately allocates the block at the same
address and writes all of it again.

Times below are in milliseconds. The two batches each had six rounds.
The slowest `free` is the maximum within a run. The next row gives
the maximum across all 12 runs. CPU time covers all triggering frees.
Elapsed time starts at the first trigger and includes the gaps.

| Metric | RC2 1% | 0.3.0 1% | RC2 5% | 0.3.0 5% |
| --- | ---: | ---: | ---: | ---: |
| Slowest `free` | 26.70 | 1.04 | 26.65 | 1.04 |
| Largest `free` across runs | 32.69 | 16.34 | 30.44 | 1.13 |
| Thread CPU time | 26.70 | 56.88 | 26.66 | 51.49 |
| Elapsed time to release all pages | 26.70 | 3348.29 | 26.66 | 323.46 |
| Allocate and write again | 76.58 | 91.53 | 76.43 | 92.08 |

In all 12 rounds per budget, the longest `free` was shorter with
0.3.0. The cost of immediately filling the block increased in 11 of
12 rounds at 1% and 9 of 12 rounds at 5%. Both versions incurred
131,060 minor faults per refill.

A separate diagnostic timed `malloc` and eight consecutive writes
to the block, six rounds per budget. Each version incurred 32 minor
faults in `malloc` and 131,028 in the writes. At 1%, median allocation
time went from 38 to 41 µs and writing from 95 to 121 ms. At 5%,
allocation went from 39 to 46 µs and writing from 97 to 110 ms.
These timings vary with activity between releases. The extra work
observed here applies to the first writes to returned pages.

## Requests during release

A separate run uses the same initial allocation with a fixed arrival
schedule of one request every 2 ms for five seconds. A request frees,
allocates and writes a 96 KiB block. Response time includes the wait
from scheduled arrival until execution. A single long pause can
delay several requests. Each column covers six runs of 2,500 requests.

| Metric | RC2 1% | 0.3.0 1% | RC2 5% | 0.3.0 5% |
| --- | ---: | ---: | ---: | ---: |
| Response p99 (ms) | 1.03 | 1.31 | 1.28 | 1.03 |
| Response p99.9 (ms) | 22.72 | 3.25 | 23.27 | 1.35 |
| Responses over 10 ms, total | 52 | 6 | 58 | 0 |
| Block resident after 1.5 s (MiB) | 0 | 147.17 | 0 | 0 |
| Block resident after 5 s (MiB) | 0 | 0 | 0 | 0 |

With continuous work for five seconds in place of scheduled arrivals,
the median time to allocate and write the block again was 56–58 ms
for all four configurations. Individual runs varied. In the absence
of further large frees, automatic release can stop partway through a
block. An explicit `malloc_trim` can still return pages in one pass.

## Memory peaks and reuse

A process keeps every sixteenth object after each of two nominal
1 GiB peaks, then works for six seconds with a 64 MiB working set.
Each pair frees one block, chooses a size, allocates a block and
writes to it. RSS is sampled during the working periods. The peak
test used six rounds on four logical CPUs.

| Metric | RC2 1% | 0.3.0 1% | RC2 5% | 0.3.0 5% |
| --- | ---: | ---: | ---: | ---: |
| Mean RSS (MiB) | 233.6 | 237.5 | 155.5 | 156.9 |
| Pairs/s | 1048k | 1059k | 1050k | 1052k |
| Pair p99.9 (µs) | 7.92 | 7.77 | 8.29 | 8.37 |
| Steady minor faults per million pairs | 983 | 971 | 4651 | 4995 |

A second test frees 256 blocks of 120 KiB each, waits and writes
30 MiB again. The wait changes from 300 ms to 1.5 seconds and
back. Light allocation activity continues during the wait. Each
process averages its three long waits. The table uses 12 processes
per version at 1% and 20 at 5%, including eight additional rounds at
5%. Both batches are included.

| Long waits | RC2 1% | 0.3.0 1% | RC2 5% | 0.3.0 5% |
| --- | ---: | ---: | ---: | ---: |
| Mean resident share | 45.07% | 33.53% | 1.81% | 1.93% |
| Waits reaching 90% release by 1.5 s | 36/36 | 36/36 | 60/60 | 59/60 |
| Allocate and write again (ms) | 11.01 | 10.43 | 10.99 | 10.68 |

## Eight threads

Each worker has a nominal 96 MiB peak and an 8 MiB working set,
then runs for five seconds. The table uses timing for every pair.
It reports paired percentage changes in throughput and p99.9 latency.
The last column gives the largest observed pair time across all runs,
including time when the worker was off the CPU.

| CPUs | Budget | Rounds | Pairs/s | Pair p99.9 | Largest pair, RC2 → 0.3.0 (ms) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 4 | 1% | 12 | −0.80% | +6.69% | 40.68 → 69.88 |
| 4 | 5% | 12 | +0.24% | +5.95% | 83.44 → 49.37 |
| 8 | 1% | 18 | −1.40% | +3.26% | 82.99 → 101.01 |
| 8 | 5% | 18 | −0.57% | −1.79% | 53.25 → 48.53 |

Timing one pair in sixteen can miss long pauses. The CSV keeps
those runs separate as `sampled`. Results depend on the machine,
load and CPU count. A 1 ms scan target cannot bound individual
system calls or application latency.

## Reading the CSV

Each row gives one metric for a matched round. Several metrics
come from the same process. Group by workload, budget and metric.
Round numbers restart within each batch. Combine `main` and `repeat`
only for the same workload and metric. The `fixed` batch covers
five seconds of continuous or scheduled work. The `split` batch
separates allocation and writing. Only `extent_full_5460` contributes
to the first table. Other layouts touch half the block (`front`)
or free adjacent 96 KiB allocations (`joined`).

The file also includes a SQLite workload with quiet and light
activity between bursts, and small allocation tests from 16 to 4096
bytes. Each small test allocates a batch and then frees the batch,
with 1.6 million pairs per combination. Modes 0, 1 and 2 run on the
main thread before worker creation, the worker and the main thread
after joining the worker. A zero budget disables automatic release.

## Running the main workloads

Build from the source tree on a 64-bit Linux system with 4 KiB pages.
Use a clean allocator environment and a new process for every run.

```sh
make
mkdir -p build
cc -O2 -Wall -Wextra -Werror -fno-builtin bench/release-extent.c -ldl -o build/release-extent
for t in peak-then-steady many-arenas learning-phases; do
    cc -O2 -Wall -Wextra -Werror -pthread -o "build/$t" "bench/$t.c"
done
lib="$PWD/libhymalloc.so"
LD_PRELOAD="$lib" HYMALLOC_VERBOSE=1 ./build/release-extent 5460 full
LD_PRELOAD="$lib" HYMALLOC_VERBOSE=1 ./build/peak-then-steady -p 1024 -w 64 -s 6 -c 2 -r 310018
LD_PRELOAD="$lib" HYMALLOC_VERBOSE=1 ./build/many-arenas -n 8 -p 96 -w 8 -s 5 -r 310018
LD_PRELOAD="$lib" HYMALLOC_VERBOSE=1 ./build/learning-phases -f 300 -s 1500 -d 4
```

Use `GLIBC_TUNABLES=glibc.malloc.trim_overhead=50` for 5%. Repeat
with the other library and the same seed. The commands exercise
the main workloads. The release test prints times in nanoseconds.
The public thread test times one pair in sixteen. The additional
timers, scheduled arrivals, SQLite and small batch experiments used
separate measurement programs.

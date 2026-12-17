# hymalloc

hymalloc is a glibc-based `malloc` for Linux. It learns how soon your
program reuses freed memory and returns idle pages to the system.
Try it with `LD_PRELOAD` without changing your code.

## Performance

With eight threads on four CPUs, **v0.3.0-rc.2** at the default 1%
budget used 160 MiB of resident memory, down from 255 MiB in RC1.
Sampled p99.9 latency fell from 13.41 to 11.23 µs. With one CPU,
p99.9 rose from 4.64 to 4.81 µs.

| Version | RSS after peak | Slowest pair | Pairs/s | RSS, 8 threads | p99.9, 8 threads | Idle pages resident |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| RC1, 1% | 250.9 MiB | 1.78 ms | 1102k | 255.1 MiB | 13.41 µs | 72.8% |
| **RC2, 1% (default)** | **237.8 MiB** | **1.67 ms** | **1103k** | **159.6 MiB** | **11.23 µs** | **49.8%** |
| RC1, 5% | 207.8 MiB | 1.80 ms | 1077k | 253.8 MiB | 16.42 µs | 1.40% |
| RC2, 5% | 157.2 MiB | 1.69 ms | 1084k | 140.0 MiB | 11.98 µs | 1.65% |

Linux ARM64 VM on Apple M5, four logical CPUs. The first five metrics
are medians of six runs, including the median of the slowest pair
in each run. Each pair frees one block, allocates another and writes
to it. The last column uses 36 waits of 1.5 seconds across 12 runs.

[Workloads and limits](BENCHMARKS.md) · [All 144 runs](bench/results/v0.3.0-rc.2.csv)

<details>
<summary>Earlier comparison of RC1 with glibc, jemalloc, mimalloc and TCMalloc</summary>

These results come from a separate set of runs with RC1.

| Allocator | RSS after peak | Slowest pair | Pairs/s | RSS, 8 threads | p99.9, 8 threads | Idle pages resident |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| glibc 2.39 | 1015.8 MiB | 1.6 ms | 1063k | 744.0 MiB | 12.4 µs | 100.0% |
| glibc, `malloc_trim` every second | 284.0 MiB | 17.5 ms | 1051k | 262.7 MiB | 15.7 µs | 47.5% |
| **hymalloc 1% (default)** | **251.5 MiB** | **4.7 ms** | **1035k** | **256.2 MiB** | **22.4 µs** | **11.6%** |
| hymalloc 5% | 210.6 MiB | 1.6 ms | 1043k | 253.9 MiB | 19.3 µs | 1.6% |
| glibc, 64 KiB mmap threshold | 782.6 MiB | 1.2 ms | 1071k | 397.1 MiB | 11.7 µs | 0.0% |
| jemalloc 5.3.0 | 845.3 MiB | 0.7 ms | 1149k | 736.3 MiB | 12.3 µs | 100.0% |
| mimalloc 3.7.1 | 1035.5 MiB | 5.4 ms | 1111k | 627.2 MiB | 11.7 µs | 100.0% |
| mimalloc 3.7.1, immediate purge | 393.1 MiB | 2.4 ms | 502k | 286.5 MiB | 25.1 µs | 0.0% |
| TCMalloc (gperftools 2.15, minimal) | 1080.3 MiB | 2.7 ms | 1197k | 730.0 MiB | 13.4 µs | 100.0% |

Ubuntu 24.04, ARM64, Docker on Apple M5. Each pair frees a block,
allocates another and writes to it. The first three metrics are medians
of three runs. The slowest pair at 1% ranged from 3.6 to **52.7 ms**.
The eight-thread columns use two runs. The last column is the median
share of freed pages still resident during six 1.5 s waits.

[RC1 methods](https://github.com/Denny-Lin/hymalloc/blob/v0.3.0-rc.1/BENCHMARKS.md) · [All 63 runs](bench/results/v0.3.0-rc.1.csv)

</details>

## Use

The [release archives](https://github.com/Denny-Lin/hymalloc/releases)
require Linux with glibc 2.34 or later. For ARM64, replace `x64` with
`arm64` in both commands.

```sh
tar xzf hymalloc-v0.3.0-rc.2-linux-x64.tar.gz
LD_PRELOAD="$PWD/hymalloc-v0.3.0-rc.2-linux-x64/lib/libhymalloc.so" ./program
```

Keep calling `free` as usual. Use a library path without spaces or
colons. Add `HYMALLOC_VERBOSE=1` before the command to check the
loaded version and budget.

### Ubuntu packages

The [PPA](https://launchpad.net/~denny0707/+archive/ubuntu/hymalloc)
provides stable packages for Ubuntu 22.04, 24.04, 26.04 and 26.10 on
amd64 and arm64. Use the archive above to try this release candidate.

```sh
sudo add-apt-repository ppa:denny0707/hymalloc
sudo apt update
sudo apt install libhymalloc0
dpkg-query -W libhymalloc0
LD_PRELOAD=/usr/lib/$(uname -m)-linux-gnu/libhymalloc.so.0 ./program
```

### From source

In a [source checkout](https://github.com/Denny-Lin/hymalloc), run

```sh
make
make check
LD_PRELOAD="$PWD/libhymalloc.so" ./program
```

Running `./libhymalloc.so` prints the version. `make install` installs
the library in `/usr/local/lib` by default. You can also link a program
with `-lhymalloc`.

## Configuration

Each arena targets 1% of elapsed time for scanning, returning pages and
the estimated cost of faulting them back in. The delay adapts to the
workload. You choose the budget with `glibc.malloc.trim_overhead` in
tenths of a percent. The default is `10`. Use `50` for 5% or `0` to
disable automatic release of idle pages.

```sh
GLIBC_TUNABLES=glibc.malloc.trim_overhead=50 LD_PRELOAD="$PWD/lib/libhymalloc.so" ./program
```

Run this example from the extracted release directory. hymalloc also
accepts the glibc malloc tunables `top_pad`, `perturb`, `mmap_threshold`,
`trim_threshold`, `mmap_max`, `arena_max`, `arena_test`, `tcache_max`,
`tcache_count` and `hugetlb`, plus the environment aliases for the first
seven. `MALLOC_CHECK_` and `glibc.malloc.check` are unsupported.

## How it works

- Free chunks of at least 64 KiB record when they became available.
  Each arena tracks how long pages stayed free before reuse.
- Each active arena uses the cost of bringing pages back and the
  observed reuse times to choose a delay. It can make an early
  decision, then updates the delay about once a second.
- If the delay prevents fresh measurements for eight active windows,
  the arena can try returning some pages early to measure their cost
  on reuse. When large frees arrive in bursts, it can split a scan
  across calls.
- After a pause, an arena can give the program time to reuse a batch
  before scanning again. Continued reuse can extend that wait within
  the one-second window.
- A large `free` can return whole pages with `MADV_DONTNEED`. Unused
  budget can accumulate for up to ten seconds. An explicit
  `malloc_trim` bypasses the wait.

## Limits

- No background thread runs a timer. If large frees stop, pages can
  stay resident until a later large `free` or `malloc_trim`.
- A workload change can take several cycles to learn. A trial can
  miss a large chunk if the estimated cost of bringing it back exceeds
  the available credit or one second of the budget.
- The budget is a target per arena. Bookkeeping and effects on other
  threads can add work. A scan aims for at most 1 ms under the lock,
  but a single `madvise` can run longer. Reusing released pages costs
  page faults.
- Preload the library at startup or link against it. Loading it later
  with `dlopen` is unsupported.
- In a multithreaded process, `fork` can deadlock if another thread
  allocates while holding a glibc lock that `fork` also needs. The
  standalone library takes the arena locks in a fork handler.

## Source and license

`src/glibc` contains the allocator from glibc 2.44 with the idle page
release changes. `src/compat` and `src/hymalloc.c` let it run as a
separate library. The [glibc branch](https://github.com/Denny-Lin/hymalloc/tree/glibc)
contains the patch series for glibc.

[Hungyu Lin](https://github.com/Denny-Lin) · [Report a bug](https://github.com/Denny-Lin/hymalloc/issues) · [Authors](AUTHORS) · [LGPL-2.1-or-later](LICENSE)

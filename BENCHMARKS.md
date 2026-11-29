# Benchmarks

The results of the README in full, and how they were made. Medians of
three runs, two with 8 threads and when idle, on Apple M5, Docker
Linux VM (aarch64), Ubuntu 24.04, with version 0.2.0 of the library.

## hymalloc against glibc

| Test | Metric | System glibc 2.39 | `malloc_trim` each second | hymalloc, 1% | hymalloc, 5% |
| --- | --- | ---: | ---: | ---: | ---: |
| After a peak | RSS while working | 1015 MiB | 163 MiB | 153 MiB | **141 MiB** |
| After a peak | RSS at the end | 1015 MiB | 134 MiB | 133 MiB | **130 MiB** |
| After a peak | Operations per second | **1144k** | **1146k** | **1147k** | 1108k |
| After a peak | Slowest call, median of the runs | 1.7 ms | 21.7 ms | **1.6 ms** | 5.0 ms |
| After a peak | Minor page faults | **0.25 M** | 0.93 M | 1.01 M | 4.33 M |
| Idle 1.5 s, after short work | Freed memory resident, mean | 100% | 32% | 8% | **3%** |
| Idle 1.5 s, after longer work * | Freed memory resident, mean | 100% | 33% | 2.2% | **1.1%** |
| 8 threads after a peak | RSS while working | 1941 MiB | 348 MiB | 344 MiB | **333 MiB** |
| 8 threads after a peak | Operations per second | **2546k** | **2548k** | **2536k** | **2502k** |
| 8 threads after a peak | Minor page faults | **0.00 M** | 0.30 M | 0.90 M | 9.15 M |

The best value of each row is in bold, with the values within 2% of
it.

\* From the 12 rounds below; the system glibc from the runs of the
other rows.

## Idle after longer work, 12 rounds

`learning-phases -f 300` with `malloc_trim` each second and hymalloc at
1% and 5%, with version 0.2.0, each run a new process. Each round ran
the three in one of the six orders, each order twice, and the rounds in
a shuffled order. Each value is the median of the freed memory resident
during the six 1.5 s waits of a run.

| Round | `malloc_trim` each second | hymalloc, 1% | hymalloc, 5% |
| ---: | ---: | ---: | ---: |
| 1 | 33.2% | 27.1% | 1.1% |
| 2 | 17.7% | 30.9% | 1.1% |
| 3 | 31.6% | 6.4% | 1.1% |
| 4 | 17.4% | 1.4% | 1.1% |
| 5 | 17.9% | 2.1% | 1.1% |
| 6 | 31.8% | 3.2% | 1.1% |
| 7 | 31.1% | 2.2% | 1.1% |
| 8 | 30.5% | 1.5% | 1.1% |
| 9 | 32.7% | 5.8% | 1.1% |
| 10 | 18.4% | 5.8% | 1.1% |
| 11 | 30.9% | 1.3% | 1.1% |
| 12 | 31.2% | 2.0% | 1.1% |

Over all 72 waits, the medians are 32.8%, 2.15% and 1.1%. With 1%,
11 rounds kept less than `malloc_trim` each second in the same round and
1 kept more; allocating the 30 MiB again took 11 to 12 ms in all three.
In each run with 1%, the first two waits after the work slowed down
still kept about three quarters of the memory, while the arena learned.

With the learner of version 0.1.0, the same 12 rounds gave 58.75% with
1%, from 1.2% to 87.9% by round: it measured the cost of page faults
mostly on the first faults after the program had been idle, which cost
several times more than the others.

## Other allocators

| Allocator | RSS after a peak | Speed after a peak | RSS with 8 threads | Resident while idle after short work |
| --- | ---: | ---: | ---: | ---: |
| hymalloc, 1% | 153 MiB | 1147k/s | 344 MiB | 8% |
| jemalloc 5.3 | 453 MiB | 942k/s | 914 MiB | 100% |
| tcmalloc (gperftools 2.15, minimal) | 1083 MiB | 1306k/s | 1908 MiB | 100% |
| System glibc, `MALLOC_MMAP_THRESHOLD_=65536` | 837 MiB | 1150k/s | 1038 MiB | 0% |
| mimalloc 3.7, `MIMALLOC_PURGE_DELAY=0` | 385 MiB | 531k/s | 714 MiB | 0% |
| mimalloc 3.7 * | 976 MiB | 1174k/s | not run | 100% |
| glibc 2.44 with the 2026 RFC * | 138 MiB | 420k/s | not run | 100% |

Rows marked * come from another run, with version 0.1.0, in which
hymalloc used 156 MiB at 1139k/s and kept 12% while idle. `scripts/compare.sh` runs mimalloc only with
`MIMALLOC_PURGE_DELAY=0`, and the RFC needs a glibc build of its own.

## Tests


- **After a peak** is `bench/peak-then-steady.c`: the program reaches
  1 GiB, frees most of it, and keeps working with 64 MiB for 30 s,
  three times. The slowest call is the longest free and malloc pair of
  a run, including a `malloc_trim` made just before it.
- **Idle** is `bench/learning-phases.c`: 30 MiB is freed and allocated
  again 1.5 s later. Before that, it is reused every 20 ms (short
  work) or every 300 ms (longer work). The share of the freed pages
  that stays resident is averaged over each 1.5 s wait.
- **8 threads** is `bench/many-arenas.c`: each thread reaches 256 MiB,
  keeps every sixteenth object, and works with 16 MiB for 30 s.
- **jemalloc** and **tcmalloc** are the packages `libjemalloc2` and
  `libtcmalloc-minimal4` of Ubuntu 24.04, run with their default
  settings: jemalloc gives memory back over 10 s, tcmalloc a little at
  a time as memory is freed.
- **A low mmap threshold** lets glibc map new chunks of 64 KiB or more
  on their own, and unmap them on `free`, without changing the
  allocator. Such requests can still reuse free memory of an arena,
  and smaller chunks stay.
- **mimalloc** was run with its default settings, and with no delay
  before it releases memory.
- **The 2026 RFC** is "malloc: madvise interior free chunks above a
  threshold", posted to libc-alpha and not merged; it releases large
  free chunks as soon as they are freed. It needs a build of glibc
  with the patch, so it is not in the script.

`scripts/compare.sh` runs the comparison of these tables in about an
hour, and `scripts/compare-summary.py` prints its medians:

```sh
make
sh scripts/compare.sh > out.txt
python3 scripts/compare-summary.py out.txt
```

jemalloc and tcmalloc come from the packages `libjemalloc2` and
`libtcmalloc-minimal4`; for mimalloc, set `MIMALLOC` to a build of it,
as the script describes. `scripts/bench.sh` is a shorter run of two
tests with the system malloc and hymalloc off, at 1% and at 5%.

In the mimalloc-bench tests, measured with an earlier version of the
learner, the time was 1.01 of glibc with 1% and 5%, and 1.18 with the
RFC.


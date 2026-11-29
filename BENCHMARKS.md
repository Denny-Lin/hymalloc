# Benchmarks

The results of the README in full, and how they were made. Medians of
three runs, two with 8 threads and when idle, on Apple M5, Docker
Linux VM (aarch64), Ubuntu 24.04, with the library at commit
`ce59fef`, which has the same learner as v0.1.0.

## hymalloc against glibc

| Test | Metric | System glibc 2.39 | `malloc_trim` each second | hymalloc, 1% | hymalloc, 5% |
| --- | --- | ---: | ---: | ---: | ---: |
| After a peak | RSS while working | 1016 MiB | 164 MiB | 155 MiB | **142 MiB** |
| After a peak | RSS at the end | 1015 MiB | 134 MiB | 134 MiB | **131 MiB** |
| After a peak | Operations per second | **1114k** | **1120k** | **1119k** | 1084k |
| After a peak | Slowest call, median of the runs | 11.0 ms | 22.8 ms | **1.6 ms** | 5.0 ms |
| After a peak | Minor page faults | **0.25 M** | 0.93 M | 1.00 M | 4.35 M |
| Idle 1.5 s, after short work | Freed memory resident, mean | 100% | 33% | 10% | **3%** |
| Idle 1.5 s, after longer work * | Freed memory resident, mean | 100% | 24% | 75% | **1%** |
| 8 threads after a peak | RSS while working | 1941 MiB | 348 MiB | 344 MiB | **326 MiB** |
| 8 threads after a peak | Operations per second | **2539k** | **2544k** | **2535k** | **2504k** |
| 8 threads after a peak | Minor page faults | **0.00 M** | 0.29 M | 0.82 M | 9.44 M |

The best value of each row is in bold, with the values within 2% of
it.

\* Two rounds of the first runs, which gave 3.5% and 83.5% for
hymalloc at 1%. The 12 rounds below replace them in the README.

## Idle after longer work, 12 rounds

`learning-phases -f 300` with `malloc_trim` each second and hymalloc at
1% and 5%, at commit `ce59fef`, each run a new process. Each round ran
the three in one of the six orders, each order twice, and the rounds in
a shuffled order. Each value is the median of the freed memory resident
during the six 1.5 s waits of a run.

| Round | `malloc_trim` each second | hymalloc, 1% | hymalloc, 5% |
| ---: | ---: | ---: | ---: |
| 1 | 31.7% | 84.3% | 0.9% |
| 2 | 30.0% | 74.1% | 0.9% |
| 3 | 30.3% | 1.5% | 0.9% |
| 4 | 30.8% | 1.2% | 1.1% |
| 5 | 30.9% | 69.4% | 1.1% |
| 6 | 18.3% | 86.9% | 1.1% |
| 7 | 31.9% | 87.9% | 1.1% |
| 8 | 33.0% | 2.6% | 1.1% |
| 9 | 30.9% | 1.5% | 1.1% |
| 10 | 30.7% | 33.5% | 1.1% |
| 11 | 29.8% | 1.6% | 1.1% |
| 12 | 17.3% | 54.5% | 1.1% |

Over all 72 waits, the medians are 32.7%, 58.75% and 1.1%. With 1%,
5 rounds kept less than `malloc_trim` each second in the same round and
7 kept more; allocating the 30 MiB again took about 10 ms in all three.

## Other allocators

| Allocator | RSS after a peak | Speed after a peak | RSS with 8 threads | Resident while idle after short work |
| --- | ---: | ---: | ---: | ---: |
| hymalloc, 1% | 155 MiB | 1119k/s | 344 MiB | 10% |
| jemalloc 5.3 | 454 MiB | 926k/s | 919 MiB | 100% |
| tcmalloc (gperftools 2.15, minimal) | 1082 MiB | 1278k/s | 1883 MiB | 100% |
| System glibc, `MALLOC_MMAP_THRESHOLD_=65536` | 837 MiB | 1124k/s | 1038 MiB | 0% |
| mimalloc 3.7, `MIMALLOC_PURGE_DELAY=0` | 386 MiB | 530k/s | 714 MiB | 0% |
| mimalloc 3.7 * | 976 MiB | 1174k/s | not run | 100% |
| glibc 2.44 with the 2026 RFC * | 138 MiB | 420k/s | not run | 100% |

Rows marked * come from another run, in which hymalloc used 156 MiB
at 1139k/s and kept 12% while idle. `scripts/compare.sh` runs mimalloc only with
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


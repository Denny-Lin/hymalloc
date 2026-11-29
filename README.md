# hymalloc

A malloc that learns when to give memory back.

glibc keeps the memory that a program frees below the top of its heap,
so a program that once reached a peak keeps that memory for the rest of
its life. Today you call `malloc_trim` on a timer, or switch to an
allocator that waits a fixed time before it releases memory. Either
way, someone has to guess a delay, and the right one depends on the
program: too short and the program faults the same memory back in, too
long and the memory stays resident.

hymalloc learns the delay instead. Each arena watches how long its
freed memory stays unused before the program takes it again, measures
what a page fault costs on this machine, and releases memory as soon as
the expected faults fit in a share of the run time that you choose.
It keeps learning while the program runs, so the delay follows the
program when its behaviour changes.

- **One setting, no delays to tune.** You choose how much time memory
  release may cost, for instance 1%; the delay is learned.
- **Learned from the program, measured on the machine.** Reuse times
  and page fault costs are observed, not assumed.
- **Short pauses.** Memory is released in small steps inside `free`,
  with no timer and no background thread. After a peak, the slowest
  call of a run took 1.6 ms, against 22.8 ms with `malloc_trim` each
  second, medians of three runs.
- **The malloc of glibc.** It is the malloc of glibc 2.44 with this one
  change, loaded with `LD_PRELOAD`. The usual `mallopt`, `malloc_trim`
  and tunables keep working, and with the budget set to 0 it works as
  the malloc of glibc.

## Performance at a glance

**With a 1% budget, the program used 85% less memory than with the
system glibc while working after a peak, at the same speed, and less
than with `malloc_trim` each second, without its 23 ms stalls.**

Compared with the system glibc and with a program that calls
`malloc_trim (0)` every second, as programs do today to give memory
back:

| Test | Metric | System glibc 2.39 | `malloc_trim` each second | hymalloc, 1% | hymalloc, 5% |
| --- | --- | ---: | ---: | ---: | ---: |
| After a peak | RSS while working | 1016 MiB | 164 MiB | $\color{green}{\textsf{155 MiB}}$ | $\color{green}{\textsf{142 MiB}}$ |
| After a peak | RSS at the end | 1015 MiB | 134 MiB | 134 MiB | $\color{green}{\textsf{131 MiB}}$ |
| After a peak | Operations per second | 1114k | 1120k | 1119k | $\color{red}{\textsf{1084k}}$ |
| After a peak | Slowest call, median of the runs | 11.0 ms | 22.8 ms | $\color{green}{\textsf{1.6 ms}}$ | $\color{green}{\textsf{5.0 ms}}$ |
| After a peak | Minor page faults | 0.25 M | 0.93 M | 1.00 M | $\color{red}{\textsf{4.35 M}}$ |
| Idle 1.5 s, after short work | Freed memory resident, mean | 100% | 33% | $\color{green}{\textsf{10\\%}}$ | $\color{green}{\textsf{3\\%}}$ |
| Idle 1.5 s, after longer work | Freed memory resident, mean | 100% | 24% | $\color{red}{\textsf{75\\%}}$ | $\color{green}{\textsf{1\\%}}$ |
| 8 threads after a peak | RSS while working | 1941 MiB | 348 MiB | 344 MiB | $\color{green}{\textsf{326 MiB}}$ |
| 8 threads after a peak | Operations per second | 2539k | 2544k | 2535k | 2504k |
| 8 threads after a peak | Minor page faults | 0.00 M | 0.29 M | $\color{red}{\textsf{0.82 M}}$ | $\color{red}{\textsf{9.44 M}}$ |

Green is better than `malloc_trim` each second and red is worse; the
others differ by less than 2% or 0.1 M faults.

Against other allocators: each cell gives the other allocator, then
how hymalloc at 1% compares with it. hymalloc used 155 MiB after a
peak at 1119k operations per second, 344 MiB with 8 threads, and kept
10% of freed memory resident while idle.

| Compared with | RSS after a peak | Speed after a peak | RSS with 8 threads | Idle after short work, resident |
| --- | ---: | ---: | ---: | ---: |
| jemalloc 5.3 | 454 MiB $\color{green}{\textsf{(66\\% less)}}$ | 926k/s $\color{green}{\textsf{(21\\% faster)}}$ | 919 MiB $\color{green}{\textsf{(63\\% less)}}$ | 100% $\color{green}{\textsf{(90\\% less)}}$ |
| tcmalloc (gperftools 2.15, minimal) | 1082 MiB $\color{green}{\textsf{(86\\% less)}}$ | 1278k/s $\color{red}{\textsf{(12\\% slower)}}$ | 1883 MiB $\color{green}{\textsf{(82\\% less)}}$ | 100% $\color{green}{\textsf{(90\\% less)}}$ |
| System glibc, `MALLOC_MMAP_THRESHOLD_=65536` | 837 MiB $\color{green}{\textsf{(81\\% less)}}$ | 1124k/s (the same) | 1038 MiB $\color{green}{\textsf{(67\\% less)}}$ | 0% $\color{red}{\textsf{(10 points more)}}$ |
| mimalloc 3.7, `MIMALLOC_PURGE_DELAY=0` | 386 MiB $\color{green}{\textsf{(60\\% less)}}$ | 530k/s $\color{green}{\textsf{(2.1x faster)}}$ | 714 MiB $\color{green}{\textsf{(52\\% less)}}$ | 0% $\color{red}{\textsf{(10 points more)}}$ |
| mimalloc 3.7 * | 976 MiB $\color{green}{\textsf{(84\\% less)}}$ | 1174k/s $\color{red}{\textsf{(3\\% slower)}}$ | not run | 100% $\color{green}{\textsf{(88\\% less)}}$ |
| glibc 2.44 with the 2026 RFC * | 138 MiB $\color{red}{\textsf{(13\\% more)}}$ | 420k/s $\color{green}{\textsf{(2.7x faster)}}$ | not run | 100% $\color{green}{\textsf{(88\\% less)}}$ |

Green is where hymalloc is better and red where it is worse. Rows
marked * come from another run, in which hymalloc used 156 MiB at
1139k/s and kept 12% while idle.

Medians of three runs, two with 8 threads and when idle, on Apple M5,
Docker Linux VM (aarch64), Ubuntu 24.04, all in the same runs except
the rows marked *. The tests and how to run them are under
[Comparison](#comparison).

## Use

```sh
make
LD_PRELOAD=$PWD/libhymalloc.so ./program
```

Run this from the top of the repository, whose path must not contain
spaces or colons, as `LD_PRELOAD` splits on them. After `make install`,
which installs the library in `/usr/local/lib`, a program can also be
linked with `-lhymalloc`.

The budget is 1% of the run time. `glibc.malloc.trim_overhead` sets
it in tenths of a percent: `GLIBC_TUNABLES=glibc.malloc.trim_overhead=50`
is 5%, and 0 turns the release off. These glibc tunables and
variables work as in glibc: `top_pad`, `perturb`, `mmap_threshold`,
`trim_threshold`, `mmap_max`, `arena_max`, `arena_test`, `tcache_max`,
`tcache_count` and `hugetlb`, and the `MALLOC_*` variables of the
first seven. `MALLOC_CHECK_` and `glibc.malloc.check` are not
supported.

`HYMALLOC_VERBOSE=1` prints one line when malloc is set up in a program
that uses the library, and `./libhymalloc.so` prints its version.
`make check` runs the tests.

hymalloc needs Linux and glibc 2.34 or later. The tests pass on
x86_64 with Ubuntu 24.04, and on aarch64 with Ubuntu 24.04, Ubuntu
22.04 and Debian 12.

## How it works

- A free chunk of 64 KiB or more records when it became free.
- When such memory is allocated again, the arena counts its pages and
  how long they had been free.
- At most once a second, when a large chunk is freed, the arena picks
  the shortest delay at which the page faults on memory used again
  would have cost no more than the budget.
  The cost of a page fault is measured, not assumed.
- The arena earns the budget as time passes and saves what it does not
  spend for up to 10 s. Releasing pages and the page faults are paid
  from it, so memory freed after a peak usually goes back within a few
  seconds.
- When a large chunk is freed, chunks that have been free for longer
  than the delay have their whole pages released with `MADV_DONTNEED`,
  as `malloc_trim` does.

The budget is a target for each arena, not a hard limit: one release
can take longer than what is left of it, and page faults are only
counted after they have happened.

## Comparison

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

`scripts/compare.sh` runs the comparison of the tables in about an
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

## Limits

- Memory is released inside `free`. A program that stops freeing
  memory keeps it until its next large `free` or `malloc_trim`.
- The budget is per arena. It does not cover recording when chunks
  became free, nor costs to other threads, such as TLB flushes.
- hymalloc does not make allocation faster than glibc. With 5%, the
  page faults made the program about 3% slower after a peak.
- The first page faults after a program has been idle take longer than
  the ones that follow, and the learner measures those. With 1%, when
  memory is used again about once a second, releasing it can then look
  dearer than the budget, and the memory is kept: after longer work,
  one run kept 84% resident while idle and the other 4%.
- With 5%, memory used again a few milliseconds after it became free
  is still released, which costs more page faults than `malloc_trim`
  each second.
- Preload the library or link with it; it cannot be loaded with
  `dlopen`.
- In a program with several threads, `fork` can rarely hang. The
  library locks malloc in a fork handler, before glibc takes some locks
  of its own in `fork`; if another thread holds one of those and
  allocates at that moment, for instance while it calls `popen` or
  `pthread_atfork`, the two wait for each other. The lock of the stdio
  stream list, the case of glibc bug 19431, is taken first and does not
  hang. jemalloc and the tcmalloc of gperftools lock the same way.
  glibc locks its own malloc last, so the change as part of glibc, on
  the `glibc` branch, does not have this limit.

## Author

Hungyu Lin, <dennylin0707@gmail.com>. Questions and bug reports are
welcome in the issues of the
[GitHub repository](https://github.com/Denny-Lin/hymalloc) or by email.

## Files

- `src/glibc`: the malloc of glibc 2.44 with the patches of the `glibc`
  branch, copied by `scripts/sync-glibc.sh`.
- `src/compat`, `src/hymalloc.c`: what these files need from the rest
  of glibc, and the setup that glibc does outside malloc.
- `tests`, `bench`, `scripts`: tests, benchmarks and the scripts that
  run them.

The `glibc` branch holds the same change as patches for glibc 2.44.

## License

LGPL-2.1-or-later, the same as glibc. See `AUTHORS` for who wrote the
malloc of glibc.

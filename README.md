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

## Performance

**With a 1% budget, the program used 85% less memory than with the
system glibc while working after a peak, at the same speed, and less
than with `malloc_trim` each second, without its 23 ms stalls.**

| Allocator | RSS after a peak | Slowest call after a peak | Speed after a peak | RSS with 8 threads | p99.9 with 8 threads | Resident while idle after longer work |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| System glibc 2.39 | 1016 MiB | 11.0 ms | 1114k/s | 1941 MiB | 28.4 µs | 100% |
| System glibc, `malloc_trim` each second | 164 MiB | 22.8 ms | 1120k/s | 348 MiB | 28.4 µs | 24% |
| **hymalloc, 1% (default)** | **155 MiB** | **1.6 ms** | **1119k/s** | **344 MiB** | **29.7 µs** | **75%** |
| hymalloc, 5% | 142 MiB | 5.0 ms | 1084k/s | 326 MiB | 41.3 µs | 1% |
| System glibc, `MALLOC_MMAP_THRESHOLD_=65536` | 837 MiB | 1.1 ms | 1124k/s | 1038 MiB | 31.5 µs | 0% |
| jemalloc 5.3 | 454 MiB | 0.7 ms | 926k/s | 919 MiB | 27.9 µs | 100% |
| mimalloc 3.7, `MIMALLOC_PURGE_DELAY=0` | 386 MiB | 0.8 ms | 530k/s | 714 MiB | 54.0 µs | 0% |
| tcmalloc (gperftools 2.15, minimal) | 1082 MiB | 0.7 ms | 1278k/s | 1883 MiB | 29.4 µs | 100% |

hymalloc's default is in bold. Lower is better in every column except
speed. Medians of three runs, two with 8 threads and when idle, all in
the same runs, on Apple M5, Docker Linux VM (aarch64), Ubuntu 24.04.
[BENCHMARKS.md](BENCHMARKS.md) describes the tests and gives more
results.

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
- `BENCHMARKS.md`: the tests behind the table above, and more results.

The `glibc` branch holds the same change as patches for glibc 2.44.

## License

LGPL-2.1-or-later, the same as glibc. See `AUTHORS` for who wrote the
malloc of glibc.

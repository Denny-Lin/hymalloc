# hymalloc

The malloc of glibc, giving idle memory back to the system.

## Performance at a glance

**With a 5% budget, hymalloc held 87% less memory than glibc after a
peak, at the same speed in the mimalloc-bench tests.** Of these 11
comparisons, it wins 6, ties 1 and loses 4:

| Compared with | Test | Metric | hymalloc, 5% | Other | Result |
| --- | --- | --- | ---: | ---: | :---: |
| glibc 2.44 | After a peak | RSS at the end | 132 MB | 1021 MB | ✅ 87% less |
| glibc 2.44 | After a peak | RSS while working | 231 MB | 1021 MB | ✅ 77% less |
| glibc 2.44 | Idle for 1.5 s | Freed memory still resident | 5% | 100% | ✅ 95% less |
| glibc 2.44 | mimalloc-bench, 15 tests | Time | 1.006 | 1.000 | ➖ same |
| glibc 2.44 | After a peak | Time | 1.036 | 1.000 | ❌ 3.6% slower |
| 2026 RFC | After a peak | Operations per second | 1172k | 429k | ✅ 2.7× faster |
| 2026 RFC | mimalloc-bench, 15 tests | Time | 1.006 | 1.177 | ✅ 15% faster |
| 2026 RFC | After a peak | RSS while working | 231 MB | 139 MB | ❌ 66% more |
| 2026 RFC | RFC's reproducer, all freed | RSS | 323 MB | 18 MB | ❌ 18× more |
| mimalloc 3.7 | After a peak | RSS while working | 252 MB | 1055 MB | ✅ 76% less |
| mimalloc 3.7 | After a peak | Operations per second | 1069k | 1112k | ❌ 3.9% slower |

Medians of three runs on Apple M5, Docker Linux VM (aarch64), with
the same malloc built into glibc 2.44 on an idle machine; the library
gives the same results within noise. mimalloc was measured
separately, interleaved with glibc. The losses come from waiting before
release: memory that may be used again is kept for a while, and
nothing is released after the last large `free`. The tests are
described under [Comparison](#comparison).

glibc returns freed memory to the system only from the top of a heap.
Memory freed below the top stays resident until the program calls
`malloc_trim`, so a program that once reached a peak keeps that memory.
hymalloc releases free pages that stay unused. Each arena learns how
long to wait, so that releasing pages and faulting them back in takes
no more than the share of the run time that you allow.

hymalloc is the malloc of glibc 2.44 with this one change, built as a
library of its own. It is off by default, and then works as the malloc
of glibc.

## Use

```sh
make
LD_PRELOAD=$PWD/libhymalloc.so GLIBC_TUNABLES=glibc.malloc.trim_overhead=10 ./program
```

`glibc.malloc.trim_overhead` is the share of the run time allowed for
releasing memory, in tenths of a percent: 10 is 1%, 50 is 5%. The
other `glibc.malloc` tunables and the `MALLOC_*` variables work as in
glibc. `HYMALLOC_VERBOSE=1` prints one line when a program starts with
the library, and `./libhymalloc.so` prints its version.

`make check` runs the tests. `make install` installs the library in
`/usr/local/lib`.

hymalloc needs Linux and glibc 2.34 or later. The tests pass on
x86_64 with Ubuntu 24.04, and on aarch64 with Ubuntu 24.04, Ubuntu
22.04 and Debian 12.

## Comparison

Apple M5, Docker Linux VM (aarch64). Each row compares runs made
together, against the malloc of glibc in the same run.

| | glibc 2.44 | hymalloc, off | hymalloc, 1% | hymalloc, 5% | glibc with the 2026 RFC | mimalloc 3.7 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Time, mimalloc-bench (15 tests, geometric mean) | 1.00 | 1.01 | 1.01 | 1.01 | 1.18 | not run |
| Peak RSS, mimalloc-bench (geometric mean) | 1.00 | 1.00 | 0.98 | 0.98 | 0.90 | not run |
| Time, after a peak | 1.00 | 1.00 | 1.01 | 1.04 | 2.83 | 0.96 |
| RSS while working, after a peak | 1021 MB | 1021 MB | 627 MB | 231 MB | 139 MB | 1055 MB |
| RSS at the end, after a peak | 1021 MB | 1021 MB | 134 MB | 132 MB | 138 MB | 962 MB |
| Freed memory still resident while idle | 100% | 100% | 23% | 5% | not run | 100% |
| Drop-in for glibc: `mallopt`, `malloc_trim`, `GLIBC_TUNABLES` | yes | yes | yes | yes | yes | no |

- **After a peak** is `bench/peak-then-steady.c`: the program reaches
  1 GB, frees most of it, and keeps working with 64 MB.
- **Idle** is `bench/learning-phases.c`: 30 MB is freed and allocated
  again 1.5 s later.
- **The 2026 RFC** is "malloc: madvise interior free chunks above a
  threshold", posted to libc-alpha and not merged; it releases large
  free chunks as soon as they are freed.
- **mimalloc** was run with its default settings; with any delay before
  release it keeps the memory, and with no delay it runs at half speed
  after a peak.
- Times on an idle machine, three runs; runs differ by up to 2%.
  mimalloc was measured on another day, three runs interleaved with
  glibc.

## How it works

- A free chunk of 64 KiB or more records when it became free.
- When such memory is allocated again, the arena counts its pages and
  how long they had been free.
- Once a second, the arena picks the shortest delay whose cost fits the
  budget: time spent releasing pages, plus page faults on memory that
  is used again. The cost of a page fault is measured, not assumed.
- When a large chunk is freed, chunks that have been free for longer
  than the delay have their whole pages released with `MADV_DONTNEED`,
  as `malloc_trim` does.

## Limits

- Memory is released inside `free`. A program that stops freeing
  memory keeps it until its next large `free` or `malloc_trim`.
- The budget is per arena. It does not cover recording when chunks
  became free, nor costs to other threads, such as TLB flushes.
- Allocation itself is as fast as in glibc; hymalloc does not make it
  faster.
- Preload the library or link with it; it cannot be loaded with
  `dlopen`.
- In a program with several threads, `fork` can rarely hang. The
  library locks malloc in a fork handler, before glibc takes some locks
  of its own in `fork`; if another thread holds one of those and
  allocates at that moment, for instance while it loads the NSS
  configuration, the two wait for each other. The lock of the stdio
  stream list, the case of glibc bug 19431, is taken first and does not
  hang. jemalloc and the tcmalloc of gperftools lock the same way. glibc
  locks its own malloc last, so the change as part of glibc, on the
  `glibc` branch, does not have this limit.

## Author

Hungyu Lin, <dennylin0707@gmail.com>. Questions and bug reports are
welcome in the issues of the
[GitHub repository](https://github.com/Denny-Lin/hymalloc) or by email.

## Files

- `src/glibc`: the malloc of glibc 2.44 with the patches of the `glibc`
  branch, copied by `scripts/sync-glibc.sh`.
- `src/compat`, `src/hymalloc.c`: what these files need from the rest
  of glibc, and the setup that glibc does outside malloc.
- `tests`, `bench`, `scripts/bench.sh`: tests and benchmarks.

The `glibc` branch holds the same change as patches for glibc 2.44.

## License

LGPL-2.1-or-later, the same as glibc. See `AUTHORS` for who wrote the
malloc of glibc.

# hymalloc

Learned release of idle free memory for glibc malloc.

glibc returns memory to the system only from the top of a heap. Free
memory below the top stays resident until the program calls
`malloc_trim`, so a program that once reached a peak can keep that
memory for the rest of its life.

hymalloc adds one tunable to glibc, `glibc.malloc.trim_overhead`. With
it, each arena releases free pages that have stayed unused for a while.
The arena learns how long its free memory usually stays unused before
it is allocated again, and picks the shortest delay that keeps the
extra time within the budget you set.

```sh
# Allow about 1% of extra time for releasing memory.
GLIBC_TUNABLES=glibc.malloc.trim_overhead=10 ./program
```

The default is 0, which leaves glibc unchanged.

## Status

Experimental. The patches apply to glibc 2.44 and are meant to be
proposed upstream.

| Patch | Change |
| --- | --- |
| 0001 | Factor out page release from `mtrim`, no functional change |
| 0002 | Let the page release helper report a failed `madvise`, no functional change |
| 0003 | Release idle free pages, with the tunable, manual and tests |

## Build

```sh
docker build --build-arg BASE=ubuntu:24.04 -t hymalloc-build docker
scripts/prepare-glibc.sh ../glibc
docker volume create glibc-build
scripts/glibc-build.sh ../glibc glibc-build
scripts/glibc-build.sh ../glibc glibc-build subdirs=malloc check
```

To run a program against the new glibc, start it through the dynamic
linker of the build tree, as `scripts/bench.sh` does:

```sh
/build/elf/ld.so --library-path /build:/build/elf:/build/nptl ./program
```

`testrun.sh` in the build tree only works for programs linked against
the build tree; other programs keep using the system glibc.

## How it works

- A free chunk of 64 KiB or more records when it became free.
- When such memory is allocated again, the arena counts the pages and
  how long they had been free, in a histogram with power-of-two
  buckets from 1 ms to about 4 s.
- Once a second, the arena picks the shortest delay whose estimated
  cost fits the budget: time spent releasing pages plus page faults on
  reused memory. Older seconds count half as much as newer ones. The
  fault cost is measured, not assumed. If the measured cost of the last
  second was over budget, the delay doubles.
- When a large chunk is freed, chunks that have been free for longer
  than the delay have their whole pages released with
  `MADV_DONTNEED`, as `malloc_trim` does.

## Results

Apple M5, Docker Linux VM (aarch64, 10 CPUs, 8 GB), glibc 2.44. Raw
data and test logs are in `results/2026-11-26/`.

`make check` in `malloc` passes with the feature off, with
`trim_overhead=1000` set for every test, and with `MALLOC_DEBUG=1`.

**Learning.** `bench/learning-phases.c` frees 30 MB and allocates it
again after 20 ms, then after 1.5 s, then after 20 ms again.

| Run | RSS, fast | RSS, slow | Realloc time, fast |
| --- | ---: | ---: | ---: |
| upstream | 31.5 MB | 31.5 MB | 3.1 ms |
| budget 1% | 31.5 MB | 13.7 MB | 3.2 ms |
| budget 5% | 31.0 MB | 2.5 MB | 3.3 ms |
| `malloc_trim` every 10 ms | 2.5 MB | 2.5 MB | 8.2 ms |
| `malloc_trim` every 1 s | 30.9 MB | 2.5 MB | 3.2 ms |

The arena keeps memory that comes back after 20 ms and releases memory
that stays unused. With 5%, the delay before release falls from 729 ms
in the first slow cycle to about 50 ms.

**After a peak.** `bench/peak-then-steady.c` reaches 1 GB, frees most
of it, and keeps working with 64 MB. Mean of three rounds.

| Run | RSS, steady | Ops/s, steady |
| --- | ---: | ---: |
| upstream | 1021 MB | 585k |
| patched, off | 1020 MB | 588k |
| budget 1% | 815 MB | 578k |
| budget 5% | 393 MB | 547k |
| `malloc_trim` every 100 ms | 155 MB | 558k |
| `malloc_trim` every 1 s | 317 MB | 582k |

Here a fixed `malloc_trim` every second does better than the learned
delay, and the 5% run costs more than its budget. The cause is not
measured yet.

## Limits

- Memory is released inside `free`. A program that stops freeing
  memory keeps it until its next large `free` or `malloc_trim`.
- The budget is per arena and covers releasing pages and the page
  faults on them. It does not cover the time `free` and `malloc` spend
  recording when large chunks became free, nor costs to other threads
  such as TLB flushes, so a program can slow down by more than the
  budget.
- With `glibc.malloc.hugetlb=2` the feature is off.
- Like `malloc_trim`, pages are released at the base page size, which
  splits transparent huge pages that are only partly free.

## License

LGPL-2.1-or-later, the same as glibc.

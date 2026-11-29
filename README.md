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
- At most once a second, when a large chunk is freed, the arena picks
  the shortest delay at which the page faults on memory used again
  would have cost no more than the budget. Older seconds count half as
  much as newer ones. The cost of a page fault is measured on memory
  that the program uses again, not assumed.
- The arena earns the budget as time passes and saves what it does not
  spend for up to 10 s. Releasing pages and the page faults are paid
  from it, so memory freed after a peak usually goes back within a few
  seconds. Its debt is at most the budget of one second.
- When a large chunk is freed, chunks that have been free for longer
  than the delay have their whole pages released with
  `MADV_DONTNEED`, as `malloc_trim` does.

The budget is a target for each arena, not a hard limit: one release
can take longer than what is left of it, and page faults are only
counted after they have happened.

## Results

`make check` in `malloc` passes on aarch64 with the feature off, with
`trim_overhead=1000` set for every test, and with `MALLOC_DEBUG=1`:
327 tests pass each time, and 42 are unsupported on that machine.

The same malloc, built as a library, is on the `main` branch, with its
comparison against `malloc_trim` each second, jemalloc, tcmalloc and
mimalloc. `results/2026-11-26/` holds the measurements of an earlier
version of these patches.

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

## Author

Hungyu Lin, <dennylin0707@gmail.com>.

## License

LGPL-2.1-or-later, the same as glibc.

# hymalloc

The malloc of glibc, giving idle memory back to the system.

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

hymalloc needs Linux and glibc 2.32 or later. The tests pass on
x86_64 with Ubuntu 24.04, and on aarch64 with Ubuntu 24.04, Ubuntu
22.04 and Debian 12.

## Results

`bench/peak-then-steady.c` reaches 1 GB, frees most of it, and keeps
working with 64 MB; it does this three times. Apple M5, Docker Linux VM
(aarch64), median of three runs:

| Run | RSS, steady | RSS at the end | Page faults |
| --- | ---: | ---: | ---: |
| malloc of the C library | 1021 MB | 1021 MB | 0.25 M |
| hymalloc, off | 1022 MB | 1022 MB | 0.25 M |
| hymalloc, 1% | 710 MB | 164 MB | 0.71 M |
| hymalloc, 5% | 244 MB | 133 MB | 0.87 M |

On an idle machine, with the same code built into glibc, this test ran
about 1% slower with a 1% budget and 3.5% slower with 5%. The tests of
mimalloc-bench showed no difference beyond noise.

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

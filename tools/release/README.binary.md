# hymalloc @VERSION@

An adaptive memory allocator for Linux, based on glibc malloc. It learns
how much freed memory to retain and when to return idle pages to the OS.

## Use

From this extracted directory:

```sh
LD_PRELOAD="$PWD/lib/libhymalloc.so" ./program
```

Replace `./program` with your program's path. Keep calling `free` as usual.
The default release budget is 1%. For 5%:

```sh
GLIBC_TUNABLES=glibc.malloc.trim_overhead=50 LD_PRELOAD="$PWD/lib/libhymalloc.so" ./program
```

Set the value to `0` to disable adaptive page release. The budget is a
maintenance-work target, not a limit on application slowdown or latency.
These binaries require Linux x86-64 or ARM64 and glibc 2.34 or later.
They are built on Ubuntu 22.04. [Package validation](https://github.com/Denny-Lin/hymalloc/actions/runs/52844306404)
covers Ubuntu 22.04, Ubuntu 24.04 and Debian 12 on both architectures.
The release page links the final archive checks.

## Performance

- [Performance results and methods](doc/benchmarks.md)
- [All recorded measurements](doc/results/2026-12-30/README.md)

## Documentation

- [Usage and configuration](doc/usage.md)
- [Design and limitations](doc/design.md)
- [Validation and known legacy-test failures](doc/testing.md)

The [complete source at this release](https://github.com/Denny-Lin/hymalloc/tree/@COMMIT@)
contains the Makefile and tests. This binary archive does not require a
compiler. The matching source archive is available with the
[release downloads](https://github.com/Denny-Lin/hymalloc/releases/tag/v@VERSION@).

[Hungyu Lin](https://github.com/Denny-Lin) · [Report a bug](https://github.com/Denny-Lin/hymalloc/issues)
· [Authors](AUTHORS) · [LGPL-2.1-or-later](LICENSE)

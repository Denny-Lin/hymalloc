# hymalloc

**Workload-adaptive malloc for Linux.**

Use `LD_PRELOAD` without changing your code. Keep calling `free` as usual;
hymalloc learns when to retain freed memory and when to return idle pages.

## Performance

**Throughput and tail latency first, then memory footprint.**

Updated comparisons with glibc, Google TCMalloc, jemalloc and mimalloc
are being prepared. [Methods and published measurements](doc/benchmarks.md).

## Use

Linux x86-64 and ARM64, with glibc 2.34 or later:

```sh
tar xzf hymalloc-v0.3.0-linux-x64.tar.gz
LD_PRELOAD="$PWD/hymalloc-v0.3.0-linux-x64/lib/libhymalloc.so" ./program
```

[Download v0.3.0](https://github.com/Denny-Lin/hymalloc/releases/tag/v0.3.0).
For ARM64, replace `x64` with `arm64` in both commands.
[Ubuntu PPA, source builds and settings](doc/usage.md).

## Documentation

- [Allocator comparisons](doc/benchmarks.md)
- [Design and limitations](doc/design.md)
- [Earlier releases and raw results](doc/history/v0.3.0.md)

[Hungyu Lin](https://github.com/Denny-Lin) · [Report a bug](https://github.com/Denny-Lin/hymalloc/issues) · [Authors](AUTHORS) · [LGPL-2.1-or-later](LICENSE)

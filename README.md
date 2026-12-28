# hymalloc

**A memory allocator for Linux that learns when to return idle pages.**

hymalloc is a glibc-based replacement for `malloc`. Use `LD_PRELOAD`
without changing your application's allocation calls. Keep calling
`free` as usual.

## Performance

**Throughput and tail latency first, then memory footprint.**

Updated comparisons with glibc, Google TCMalloc, jemalloc and mimalloc
are being prepared. Published measurements and comparison tables remain
available with their original version labels.
[Results and methods](doc/benchmarks.md).

## Adaptive memory release

- **Learn from reuse.** Observe how long freed pages stay idle and
  how much it costs to bring them back. Use those measurements to
  decide when to retain memory and when to return it to the system.
- **Adapt each release step.** Use measured release costs to choose
  how many pages to return at a time.
- **Choose a budget.** The default release budget is 1%. Use 5% to
  allow more work on memory release. The budget is a target per arena,
  including estimated page-fault costs, rather than a cap on total
  application slowdown.

Release runs during allocator activity. It does not need a background
timer. [Design and limitations](doc/design.md).

## Use

Linux x86-64 and ARM64, with glibc 2.34 or later:

```sh
tar xzf hymalloc-v0.3.0-linux-x64.tar.gz
LD_PRELOAD="$PWD/hymalloc-v0.3.0-linux-x64/lib/libhymalloc.so" ./program
```

[Download v0.3.0](https://github.com/Denny-Lin/hymalloc/releases/tag/v0.3.0).
For ARM64, replace `x64` with `arm64` in both commands.
[Ubuntu PPA, source builds and settings](doc/usage.md).

To select the 5% budget, run from the extracted release directory:

```sh
GLIBC_TUNABLES=glibc.malloc.trim_overhead=50 LD_PRELOAD="$PWD/lib/libhymalloc.so" ./program
```

Use `0` instead of `50` to disable adaptive release.

## Documentation

- [Allocator comparisons](doc/benchmarks.md)
- [Design and limitations](doc/design.md)
- [Earlier releases and raw results](doc/history/v0.3.0.md)

[Hungyu Lin](https://github.com/Denny-Lin) · [Report a bug](https://github.com/Denny-Lin/hymalloc/issues) · [Authors](AUTHORS) · [LGPL-2.1-or-later](LICENSE)

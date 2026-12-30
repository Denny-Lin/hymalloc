# hymalloc

An adaptive memory allocator for Linux, based on glibc malloc. It learns
how much freed memory to retain and when to return idle pages to the OS.
Use it with `LD_PRELOAD` without changing your code.

**v0.4.0.** [Download](https://github.com/Denny-Lin/hymalloc/releases/tag/v0.4.0) · [Changes and validation](doc/releases/v0.4.0.md).

## Performance

Same-machine comparisons with glibc, Google TCMalloc, jemalloc and mimalloc.
Five GitHub VMs per architecture, twelve paired rounds on each VM.
Measured [2026-12-30](doc/results/2026-12-30/README.md) as `0.3.1-dev`.
v0.4.0 retains these algorithms.

| Platform | Allocator | Throughput, M alloc/s ↑ | p99, µs ↓ | p99.9, µs ↓ | Peak RSS index ↓ |
| --- | --- | ---: | ---: | ---: | ---: |
| x86-64 | glibc 2.44 | 32.633 | 0.090 | 0.155 | 1.000 |
| x86-64 | glibc + trim every second | 32.501 | 0.090 | 0.160 | 1.000 |
| x86-64 | Google TCMalloc | 30.934 | 0.140 | 0.288 | 1.574 |
| x86-64 | Google TCMalloc + background | 30.865 | 0.140 | 0.280 | 1.576 |
| x86-64 | jemalloc 5.4.0 | 30.655 | 0.424 | 0.632 | 1.164 |
| x86-64 | mimalloc 3.7.3 | 36.686 | 0.090 | 0.508 | 1.616 |
| x86-64 | **hymalloc 1%** | 37.043 | 0.060 | 0.116 | 1.031 |
| x86-64 | **hymalloc 5%** | 36.836 | 0.060 | 0.120 | 1.029 |
| ARM64 | glibc 2.44 | 23.951 | 0.104 | 0.232 | 1.000 |
| ARM64 | glibc + trim every second | 23.894 | 0.104 | 0.232 | 0.989 |
| ARM64 | Google TCMalloc | 14.557 | 0.424 | 0.852 | 1.358 |
| ARM64 | Google TCMalloc + background | 14.606 | 0.420 | 0.852 | 1.364 |
| ARM64 | jemalloc 5.4.0 | 24.293 | 0.104 | 0.876 | 0.938 |
| ARM64 | mimalloc 3.7.3 | 23.067 | 0.224 | 1.768 | 1.389 |
| ARM64 | **hymalloc 1%** | 23.469 | 0.168 | 0.280 | 0.800 |
| ARM64 | **hymalloc 5%** | 23.483 | 0.168 | 0.280 | 0.800 |

Throughput and tails are the **four-thread burst workload**. Allocation
latency includes writing the payload and clock overhead. Throughput and
latency values are medians across VM-level medians, not pooled-call
quantiles. Peak RSS is a
separate **11-program fixed-work index**, with glibc = 1.000. Win/loss
statements use paired ratios, not division of these displayed medians.

- **x86-64:** both budgets had higher burst throughput and lower p99 and
  p99.9 than glibc, Google TCMalloc and jemalloc. Throughput versus mimalloc
  was inconclusive, with lower p99 and p99.9.
- **ARM64:** burst throughput was about 2% below glibc and 3.4% below
  jemalloc. p99 was 62–63% higher than both. p99.9 was 22–23% higher than
  glibc but 68% lower than jemalloc. Both budgets beat Google TCMalloc and
  mimalloc on burst throughput, p99 and p99.9.
- **Other workloads:** the fixed-work speed index was 5.6–6.7% below
  mimalloc. ARM64 `malloc-large` took 32–34% longer than glibc. Several
  `free` tails were also worse than mimalloc. The burst table is not an
  overall ranking.

### Memory

The fixed-work peak RSS index was about **3% above glibc on x86-64** and
**20% below glibc on ARM64**. It was lower than Google TCMalloc, jemalloc
and mimalloc on both architectures. These are observed process peaks,
not idle retention or a memory ceiling.

[Full results, losing cases, confidence intervals and methods](doc/benchmarks.md)
· [All recorded measurements](doc/results/2026-12-30/README.md)

## Use

Build on Linux x86-64 or ARM64:

```sh
make
LD_PRELOAD="$PWD/libhymalloc.so" ./program
```

Keep calling `free` as usual. The default release budget is 1%. For 5%:

```sh
GLIBC_TUNABLES=glibc.malloc.trim_overhead=50 LD_PRELOAD="$PWD/libhymalloc.so" ./program
```

Set the value to `0` to disable adaptive page release. The budget is a
maintenance-work target, not a limit on application slowdown or latency.
[Binaries, Ubuntu PPA and configuration](doc/usage.md).

## Documentation

- [Benchmark results and reproduction](doc/benchmarks.md)
- [Design and limitations](doc/design.md)
- [Validation and known legacy-test failures](doc/testing.md)
- [Historical v0.3.0 results](doc/history/v0.3.0.md)

[Hungyu Lin](https://github.com/Denny-Lin) · [Report a bug](https://github.com/Denny-Lin/hymalloc/issues) · [Authors](AUTHORS) · [LGPL-2.1-or-later](LICENSE)

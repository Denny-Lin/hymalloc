# Benchmark results

[README](../README.md) · [All data](results/2026-12-30/README.md) · [Historical releases](history/v0.3.0.md)

## Competitor comparison: 2026-12-30

This batch measured hymalloc **0.3.1-dev on base-test**.
v0.4.0 retains its allocator algorithms and updates version metadata.
The measurements are not relabeled as fresh v0.4.0 runs. Release changes
and a separate comparison with v0.3.0 are in
[the release notes](releases/v0.4.0.md).
The [completed GitHub run](https://github.com/Denny-Lin/hymalloc/actions/runs/52728191692)
used source and harness commit `1a31336231584314f4dc2a7aeabef39bb3d1e3a9`,
with src tree `9262a9773761689e1f516fc783a7a18c4f9532f4`.
Both native builds, all ten measurement VMs and the final report succeeded.
The allocator source and Makefile did not change for the comparison.

## Throughput and tail latency

The headline workload, selected before measurement, is **burst4**: four
threads repeatedly allocate and write 2,000 blocks each, then free them.
Block sizes are 16–1,000 bytes. Throughput includes allocation, writes and
frees. Allocation latency includes payload writes and clock overhead.
It is not service-request latency.

The table below reports **direct paired percentage changes** relative to
each named reference. Positive throughput changes favor hymalloc. Negative
latency changes favor hymalloc. Inconclusive means the 95% ratio interval
includes 1. Full intervals are in the [original report](results/2026-12-30/overview.md).

| Platform | Reference | 1% throughput | 1% p99 | 1% p99.9 | 5% throughput | 5% p99 | 5% p99.9 |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| x86-64 | glibc | +11.38% | -29.39% | -28.46% | +11.10% | -29.46% | -27.67% |
| x86-64 | glibc + trim/s | +11.53% | -30.43% | -30.14% | +11.28% | -30.43% | -28.91% |
| x86-64 | Google TCMalloc | +18.87% | -53.96% | -56.92% | +18.81% | -53.96% | -56.65% |
| x86-64 | Google + background | +19.05% | -54.35% | -57.04% | +19.15% | -54.35% | -56.68% |
| x86-64 | jemalloc | +19.89% | -85.37% | -82.63% | +19.48% | -85.34% | -82.51% |
| x86-64 | mimalloc | -0.91% (inconclusive) | -30.53% | -79.34% | -1.18% (inconclusive) | -30.53% | -79.01% |
| ARM64 | glibc | -2.00% | +63.05% | +22.48% | -1.94% | +61.50% | +22.29% |
| ARM64 | glibc + trim/s | -1.73% | +62.29% | +23.49% | -1.77% | +60.75% | +23.11% |
| ARM64 | Google TCMalloc | +60.71% | -59.74% | -67.23% | +60.88% | -60.10% | -67.25% |
| ARM64 | Google + background | +60.50% | -59.28% | -67.29% | +60.80% | -59.83% | -67.58% |
| ARM64 | jemalloc | -3.42% | +63.05% | -68.34% | -3.37% | +62.29% | -68.48% |
| ARM64 | mimalloc | +1.78% | -24.88% | -84.02% | +1.83% | -25.07% | -84.19% |

The absolute headline values on the homepage are medians across VM-level
medians. Win/loss statements use within-round paired ratios instead.
Dividing two displayed absolute medians need not reproduce a paired ratio.
The same-binary glibc control is retained in the full data.

### Program speed

Eleven fixed-work programs permit elapsed-time comparison. The speed
index below uses inverse elapsed-time ratios, with equal program and VM
weights. It is not operations/s or the speedup of an arbitrary application.
The four own-timed programs are excluded from this index.

| Reference | x86-64 1% speed | x86-64 5% speed | ARM64 1% speed | ARM64 5% speed |
| --- | ---: | ---: | ---: | ---: |
| glibc | +7.66% | +7.47% | +0.36% (inconclusive) | +0.22% (inconclusive) |
| glibc + trim/s | +8.12% | +8.28% | +0.95% | +0.82% |
| Google TCMalloc | +6.36% | +6.35% | +9.18% | +8.91% |
| Google + background | +6.36% | +6.50% | +9.38% | +9.25% |
| jemalloc | +33.15% | +33.21% | +31.66% | +31.60% |
| mimalloc | -5.62% | -5.64% | -6.57% | -6.71% |

### Important losing cases

The burst headline does not establish an overall winner:

- On ARM64, burst4 throughput loses to glibc and jemalloc. Its allocation
  p99 loses to both. Allocation p99.9 loses to glibc but beats jemalloc.
- Against mimalloc, the fixed-work speed index is lower on both
  architectures, even though many allocation tails are shorter.
- On ARM64, the large-allocation call workloads have longer allocation
  p99 and p99.9 than mimalloc. The one-thread large1 allocation p99 also
  loses to Google TCMalloc, while four-thread large4 allocation p99 improves.
- On x86-64, 5% mix4 allocation p99 is about 2% longer than Google TCMalloc.
  On ARM64, 5% mix4 allocation p99.9 is about 1% longer than jemalloc.
- Several free tails lose to mimalloc. For example, ARM64 tiny4 free p99.9
  is 114% longer at 1% and 118% longer at 5%.

The following whole-program elapsed-time increases are separate from the
call workload quantiles. Positive values mean the program took longer.
Every cell below has its paired 95% interval above 1.

| Platform | Workload | Reference | 1% extra elapsed time | 5% extra elapsed time |
| --- | --- | --- | ---: | ---: |
| x86-64 | mstressN | Google TCMalloc | +13.60% | +11.16% |
| x86-64 | mstressN | Google + background | +14.25% | +10.64% |
| x86-64 | malloc-large | mimalloc | +28.85% | +31.22% |
| x86-64 | mstressN | mimalloc | +43.38% | +39.75% |
| ARM64 | malloc-large | glibc | +31.70% | +33.95% |
| ARM64 | malloc-large | mimalloc | +40.61% | +43.05% |
| ARM64 | mstressN | mimalloc | +32.77% | +32.64% |

These are examples, not the complete loss list. The repository preserves
[every detected call losing case](results/2026-12-30/losing-calls.csv),
[every slower fixed-work program](results/2026-12-30/losing-fixed-work.csv)
and [every summary metric](results/2026-12-30/summaries.csv).
Intervals are per-metric, without a multiple-comparison adjustment.

## Memory

Memory is the **observed whole-process peak RSS index over eleven
fixed-work programs**, not the burst4 working set. Positive changes below
mean higher RSS. Negative changes mean lower RSS.

| Reference | x86-64 1% RSS | x86-64 5% RSS | ARM64 1% RSS | ARM64 5% RSS |
| --- | ---: | ---: | ---: | ---: |
| glibc | +3.06% | +2.85% | -20.03% | -20.04% |
| glibc + trim/s | +3.12% | +2.93% | -19.13% | -19.15% |
| Google TCMalloc | -34.50% | -34.58% | -41.13% | -41.14% |
| Google + background | -34.63% | -34.67% | -41.47% | -41.47% |
| jemalloc | -11.38% | -11.57% | -14.70% | -14.68% |
| mimalloc | -36.18% | -36.32% | -42.29% | -42.28% |

This batch did not measure idle retention, the time to return pages, an
RSS ceiling or equal-live-object allocator overhead. Process peaks include
metadata, background threads and workload interleaving. The all-15-program
RSS index is retained as supporting data, with the four own-timed loads
included, and is not used for the homepage memory comparison.

## CPU

The CPU index uses the same eleven fixed-work programs. Positive changes
mean more whole-process CPU time, and negative changes mean less.

| Reference | x86-64 1% CPU | x86-64 5% CPU | ARM64 1% CPU | ARM64 5% CPU |
| --- | ---: | ---: | ---: | ---: |
| glibc | -7.83% | -7.59% | -1.56% | -1.41% |
| glibc + trim/s | -8.18% | -8.19% | -2.14% | -1.99% |
| Google TCMalloc | -5.60% | -5.57% | -8.25% | -8.08% |
| Google + background | -5.72% | -5.70% | -8.41% | -8.27% |
| jemalloc | -24.92% | -24.93% | -24.26% | -24.23% |
| mimalloc | +5.54% | +5.62% | +7.16% | +7.36% |

The budget names are maintenance-work targets, not measured total CPU
percentages or slowdown limits. This run does not establish a general
advantage for 5% over 1%.

## Comparison with v0.3.0: 2026-12-31

The later [completed six-VM run](https://github.com/Denny-Lin/hymalloc/actions/runs/52816446078)
compares the unmodified current allocator with v0.3.0 and three temporary
prefetch variants. None of those variants was adopted. The current profile
still uses version `0.3.1-dev` and src tree
`9262a9773761689e1f516fc783a7a18c4f9532f4`.

This batch has three native VMs per architecture. ARM64 uses two
Neoverse-N2 and one Neoverse-V3. All three x86 hosts use different AMD EPYC
models. Calls have twelve paired rounds and programs have six, with THP
`madvise`. Intervals use three VM centers and Student t with two degrees
of freedom. This is a separate batch from the ten-VM competitor table.

Against v0.3.0, x86 burst4 throughput is 13–14% higher and allocation p99
is 29–30% lower. ARM64 allocation p99 is about 51% higher and p99.9 about
30% higher. The ARM throughput central estimates are 9% higher, but their
intervals include no difference. These allocation tails include payload
writes. They are not service-request latency.

Memory depends on the workload. The five fixed-work program RSS index is
near unchanged, while espresso uses more and alloc-test uses less. Rptest
shows substantially higher observed RSS but is excluded from that index
because its work-rate comparison is different. The
[release notes](releases/v0.4.0.md#memory-compared-with-v030) give the
program set, index values, individual changes and the earlier mixed-work
memory comparison. A near-flat index does not mean every program uses the
same memory.

All 12,960 measured records and all 8,208 report metrics were independently
checked against the raw results. The report and raw stdout, stderr,
invocations and resource records are attached to the completed run. The
existing [2026-12-30 exported data](results/2026-12-30/README.md) remain the
unchanged competitor batch and do not contain these later measurements.

## Competitor batch: machines, libraries and settings

- Ubuntu 24.04, five VMs on x86-64 and five on ARM64. Every VM runs all
  nine profiles, including hymalloc 1% and 5%, sequentially.
- x86 CPUs: AMD EPYC 7763, 9V45 and 9V74. ARM CPUs: Neoverse-N2.
  This is not an Intel comparison or a new operating-system support list.
- Transparent huge pages: `madvise` on every measurement VM.
- Every profile uses the same built glibc 2.44 loader and runtime.
  `glibc.pthread.rseq=0` is common to all profiles. Both Google modes must
  verify that their own per-CPU caches are active.
- Both hymalloc profiles load the identical GCC `-O2 -g` library.
  `glibc.malloc.trim_overhead` is explicitly 10 or 50. Actual initialized
  version, budget and allocation-symbol providers are checked in every
  tested process. The library is built with its ordinary Makefile.
- Google uses native Clang 19.1 and the official normal 8 KiB target.
  The background profile starts `ProcessBackgroundActions`. Its recorded
  background release rate is zero, so this runs cache maintenance rather
  than the production-fleet adaptive page-release policy.
- Jemalloc and mimalloc use release shared builds and default runtime
  settings. Mimalloc's default native architecture optimization is retained.
  No vendor source is patched to favor hymalloc.

| Component | Version | Commit |
| --- | --- | --- |
| glibc | 2.44 | `c3a3a9808ad3ab4a3336836833f83288b672ccbf` |
| Google TCMalloc | 2026-12-28 snapshot | `f9549571044cb9184e58ab0c4d1c06b2991802d8` |
| jemalloc | 5.4.0 | `7a34f18502e7b222724097cdcd499b437d189acc` |
| mimalloc | 3.7.3 | `b6d7aea7fb5715860553ed358d8beccab6de7902` |
| mimalloc-bench | Pinned source | `79054440fe3de71e812dd53fbdae2d294cc96c67` |

Exact versions are in [versions.json](../bench/compare/versions.json).
The competitor DSOs, runtime, benchmark executables and inputs are the
unchanged files from validated build run
[52276457365](https://github.com/Denny-Lin/hymalloc/actions/runs/52276457365).
Only hymalloc and the common startup verifier are newly built. All measured
timings are from the current run, not copied from the earlier baseline.
The original manifest hashes and candidate src tree are pinned in
[baseline.json](../bench/compare/baseline.json). Compiler, linker, build
flags and library identities are retained in the run artifacts.

## Workloads and metrics

The eleven call workloads are tiny1, tiny4, mix1, mix4, burst1, burst4,
peak1, peak4, cross4, large1 and large4. They cover small allocations,
mixed sizes, bursts, retained peaks, cross-thread frees and large blocks.
The large call workload writes the first byte every 4 KiB rather than
filling every block. It must not be substituted for the whole-program
`malloc-large` result. See [calls.c](../bench/programs/calls.c) for the
exact sizes, access patterns, warmup and measurement intervals.

The fifteen program loads come from the pinned mimalloc-bench source.
Larson, sized Larson, xmalloc and rptest run for prescribed durations and
report their own operation rates. They are excluded from fixed-work speed
and CPU indices. The eleven remaining loads have fixed work. Rptest uses
`CLOCK_MONOTONIC` worker intervals despite printing CPU second, so its
rate is not OS CPU efficiency.

- Call throughput is allocations divided by the common measured worker
  wall interval, including cross-thread consumer drain.
- `malloc` latency includes payload writes. `free` is timed separately.
  Both include clock measurement overhead.
- Histograms report the occupied bin's lower bound using nearest rank,
  with at most 1/64 relative bin error. There is no 20 ns reporting floor.
- p99, p99.9 and p99.99 require at least 1,000, 10,000 and 100,000
  observations respectively in every necessary pair. Missing support
  produces NA, not a zero or an invented tail.
- Quantile summaries are medians of per-run quantiles, not pooled-call
  quantiles. The full counts and VM ranges are preserved.
- Whole-process elapsed time, CPU time, peak RSS and minor faults come
  from the child launcher. They include startup verification overhead.

## Pairing and confidence intervals

Each VM runs twelve rounds. Odd rounds randomize profile order for each
workload, and the following round reverses that order. Workload seed and
arguments match within a round. Every invocation keeps its raw output,
settings and status. No measurement runs overlap within a VM.

For each VM and workload, take the median of twelve paired log ratios.
Across the five VMs, take the mean of those centers and a two-sided
Student t interval with four degrees of freedom. Indices give each
selected program and VM equal weight. The twelve rounds are not twelve
independent physical machines. VM co-location is not controlled.

Every hymalloc/reference ratio is calculated directly from the same
round and VM. It is not the quotient of two separately summarized ratios
to glibc. An interval crossing 1 is inconclusive, not proof of equivalence.
Intervals are per-metric and do not adjust for multiple comparisons.

## Validation and reproduction

Before measurement, each profile must pass allocation-provider, zeroing,
alignment, realloc-content and cross-thread-free checks. Negative controls
must catch missing providers, swapped budgets, missing results and altered
fixed binaries. Both builds and all ten hosts ran these checks. The final
report requires the full planned grid and matching raw output.

The run contains **28,350 invocations**: 28,080 measured and 270 warmup.
An offline audit checked every raw record and independently recomputed
all 1,920 direct summary metrics. This was data analysis, not another
performance run. The [numeric data and metadata](results/2026-12-30/README.md)
are committed alongside this document. Full raw stdout, stderr and invocation
records remain in GitHub artifacts, currently expiring on 2027-03-30.

The pinned [workflow](https://github.com/Denny-Lin/hymalloc/blob/1a31336231584314f4dc2a7aeabef39bb3d1e3a9/.github/workflows/competitors.yml)
and [harness instructions](../bench/compare/README.md) define the build,
checks, twelve-round commands and final report. Rerun them on GitHub at the
recorded commit while the fixed baseline artifacts remain available.
The original fixed bundles expire on 2027-03-28. After expiry, a new baseline
requires another validated native build and explicit manifest pins.

The earlier full correctness run used the same src tree. Its scope and
known retired-policy test failures are described in [Testing](testing.md).
A successful comparison does not convert those old assertions into passing
correctness tests.

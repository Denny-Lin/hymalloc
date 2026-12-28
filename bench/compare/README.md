# Fixed competitor baseline

This experiment builds stock glibc, Google TCMalloc, jemalloc and mimalloc
at the revisions in [versions.json](versions.json). It changes no hymalloc
product source. All builds, validation and measurements run on GitHub.

## Runtime and configurations

Every tested process uses the same built glibc 2.44 loader and runtime,
including when another allocator replaces malloc. The bundle preserves
library, executable and build metadata checksums. Native x86-64 and ARM64
bundles are built once, then reused across five VMs per architecture.

The comparison has seven labeled configurations:

| Profile | Configuration |
| --- | --- |
| glibc | Stock glibc 2.44 malloc |
| glibc-same | The same glibc binary again, as a noise control |
| glibc-trim | The same glibc, with a thread calling malloc_trim once per second |
| google | Official normal 8 KiB target, without an application background thread |
| google-bg | The same Google binary with ProcessBackgroundActions on a thread |
| jemalloc | Release shared build with default runtime settings |
| mimalloc | Release shared build with default runtime settings |

Google's background release rate is not increased. Its actual rate and
subrelease intervals are recorded. A zero rate inhibits background page
release even when cache maintenance runs. This is not a reproduction of
Google's production-fleet adaptive policy.

All profiles use glibc.pthread.rseq=0 so Google's own per-CPU registration
can work. Both Google configurations must report active per-CPU caches.
Kernel transparent huge pages use madvise mode. Mimalloc's default
architecture optimization setting is retained, including ARMv8.1 atomics.
Google uses native Clang 19.1 on both architectures. The GCC shared build
failed ARM content validation: an invalid rseq critical-section pointer
caused a kernel-generated SIGSEGV. A GCC build is retained separately for
diagnosis and is not used for measured results. This does not yet identify
whether the compiler, assembler or linker caused the invalid pointer.
Compiler versions, options, actual link commands, linker versions and the
runner image are saved. All providers must pass validation before timing.

## What is measured

- Fifteen programs from the pinned mimalloc-bench source. Eleven execute a
  fixed workload. Four run for a prescribed time and report their own rate.
  Those four are excluded from the fixed-work CPU and speed indices.
- Eleven call workloads on one or four threads, including mixed sizes,
  bursts, peaks, cross-thread frees and large allocations.
- Call throughput is allocations divided by the common worker wall
  interval, including consumer drain. malloc latency includes writing the
  payload. free latency is timed separately. Both include clock overhead.
- Histogram quantiles use the nearest rank and the occupied bin's lower
  bound, with at most 1/64 relative bin error. The raw values are retained
  without a 20 ns floor.
- p99, p99.9 and p99.99 require at least 1,000, 10,000 and 100,000
  observations respectively in every necessary pair. Insufficient samples
  produce NA. Large-allocation tails can therefore be unavailable.
- Peak RSS is observed process memory, including allocator metadata and
  background threads. It does not measure idle retention or heap-only size.
- The rptest label says CPU second, but its timer uses CLOCK_MONOTONIC.
  Its result is operations divided by summed measured worker intervals.
  It is not OS CPU efficiency or complete-program wall throughput.

## Ordering and checks

Each VM runs twelve rounds. Odd rounds randomize profile order for every
workload, and the next round reverses that order. Tests run sequentially
inside each VM. The same workload seed applies to all profiles in a round.

The verifier runs inside each tested process after constructors. It checks
the actual DSO for malloc, free, calloc, realloc and aligned allocation,
as well as the fixed libc and vendor version getters. A startup banner
alone is insufficient. Content, zeroing, alignment, realloc growth and
cross-thread frees are checked before timing.

Negative checks require a wrong or absent provider to exit with the
specified diagnostic. The result validator must reject missing runs,
missing profiles, missing timed-program results, duplicate results,
unbalanced order, incomplete usage and missing library identities.

Raw stdout, stderr, invocation arguments, settings and statuses are kept
for warmups and every measured invocation. No per-run output is overwritten.
Every planned result and its raw files must agree before reporting.

## Statistical summaries

The primary reference is stock glibc. For each VM and workload, take the
median of twelve paired log ratios. Summaries use the mean across five VMs
and a two-sided t interval with four degrees of freedom. A median of
per-run quantiles is not a quantile of pooled calls.

The headline call workload is burst4. Full per-workload absolute values,
paired ratios, sample counts and intervals remain available. Indices across
programs weight the selected workloads equally and do not describe an
arbitrary company's production throughput.

## Reproduction and evidence

[competitors.yml](../../.github/workflows/competitors.yml) contains the exact
source checkouts, packages, build commands and VM matrix. Its build jobs
produce a relocatable competitors-bundle.tar.gz. Its measurement jobs
extract that same bundle, validate it and run:

    python3 bench/compare/check.py bundle host-check
    python3 bench/compare/run.py bundle out --rounds 12 --seed 9101

The seed suffix is the VM number from 1 through 5. Full reporting requires
five x86-64 and five ARM64 artifacts from the same workflow run:

    python3 bench/compare/report.py all report

The workflow retains each host's raw output, build validation and final
report as artifacts. A failed job does not become a zero or a missing
sample in the published comparison.

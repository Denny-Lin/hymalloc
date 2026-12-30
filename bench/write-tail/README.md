# Allocation-followed-by-write experiment

This experiment investigates the ARM burst tail in the small-block path.
It does not change the product source or select a new default. Builds,
executable checks and workloads run only on GitHub, on `base-test`.

The preceding [ARM diagnosis](../diagnose-arm/README.md) established that
the current burst throughput is higher than v0.3.0, while its allocation
and following payload-write tails are worse. Split timings locate the
regression in payload writes. Suppressing recurring maintenance did not
fix it. These results narrow the cause but do not identify a particular
cache, TLB or coherence mechanism.

Earlier full-object prefetch improved the ARM burst tail but reduced
Larson throughput by 41–43%. The middle/last-address, extra-line, donor
cursor and class-start-color experiments also failed their screens. They
are not repeated here.

## Separate interventions

| Library | Difference from the frozen current source |
| --- | --- |
| old | Unmodified v0.3.0, commit `87fe0f33a5e4e1695d383a54165e89d63d89d611` |
| current | Unmodified source at `3a51ff602eaba7f7cce2c70f0c8777978d090e04` |
| same | The exact current library again, as a noise control |
| read-hint | Change only the next-object prefetch access hint from write to read |
| l2-hint | Keep the next-object write hint and use compiler locality level 2 instead of the default 3 |
| pack-read | Keep the fast-path hint and read-prefetch the first address of each valid object when an allocation activates a pack |

The current source tree is `9262a9773761689e1f516fc783a7a18c4f9532f4`.
All variants preserve allocation policy, pack order, slab geometry,
metadata, ownership, learner code and maintenance paths. Timing changes
can still affect the learner's later observations. Source patches, build logs,
checksums and full disassemblies are saved. Hint names describe compiler
requests, not guarantees about the physical cache or CPU behavior. The
actual emitted instructions must be checked on each architecture.

Pack prefetch uses the existing number of valid pointers, without a new
lookahead parameter. It may spend more time at refill or fetch objects
that the caller never uses. Neither a hardware-derived setting nor this
bounded prefetch loop constitutes learning the caller's payload accesses.

## Comparison and limits

Each of three native ARM and three native x86 GitHub VMs runs all six
families at both 1% and 5%, sequentially with THP `madvise`. Each build
reuses the exact validated native runtime and benchmark binaries from
[the fixed comparison build](https://github.com/Denny-Lin/hymalloc/actions/runs/52276457365).
The old and current libraries use their ordinary Makefiles and GCC
`-O2 -g`. This is a mechanism screen, not complete release acceptance or
coverage of all ARM and x86 models.

The unchanged call benchmark runs twelve rounds of tiny1/4, mix1/4,
burst1/4, peak1/4, cross4 and large1/4. Allocation latency includes the
payload writes. Free is timed separately. Six program rounds cover
cfrac, espresso, Larson, single- and multithreaded alloc-test, rptest and
the original malloc-large. RSS, process CPU and faults are retained.
For fixed-duration programs, reported throughput is the work-normalized
speed metric. Their RSS and raw process CPU are not equal-work comparisons.
Rptest's self-reported rate uses worker activity time, not OS CPU seconds.

A separate generated call benchmark runs six burst4 rounds, splitting
allocation from payload writes. Its extra clocks perturb the workload.
These phase timings explain a mechanism and do not replace the unchanged
benchmark's performance numbers. No timing allocator is instrumented.

Every odd round shuffles profiles and the next reverses their order.
Arguments and seeds match within each same-VM pair. Raw invocation,
status, usage, provider/version/budget checks, output and the planned full
grid are validated. All original files and newly built helpers have
sealed hashes. Missing results or unsupported quantiles fail validation
or appear as NA, never as zero. p99/p99.9/p99.99 require at least
1,000/10,000/100,000 samples respectively.

Reports compare each intervention with both current and old. They take
the median paired log ratio within each VM, then the mean of three VM
centers and a two-sided Student t interval with two degrees of freedom.
Intervals are per metric without multiple-comparison adjustment. An
interval crossing one is inconclusive. A clear throughput or program
speed regression, or worse p99/p99.9 allocation or free latency, rejects
a candidate in this screen. A smaller tail alone is insufficient.
Passing this screen would still require broader correctness and memory
acceptance before adopting a product change.

The [workflow](../../.github/workflows/write-tail.yml) saves all evidence.
It does not update `main`, tags, releases or the Ubuntu PPA.

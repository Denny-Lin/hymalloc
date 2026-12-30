# ARM diagnosis against v0.3.0

This is a diagnostic experiment on `base-test`, not a product change.
Builds, executable checks and measurements run only on GitHub. The product
source and the released v0.3.0 tag remain unchanged.

The current candidate uses src tree
`9262a9773761689e1f516fc783a7a18c4f9532f4`. The release is pinned at
`87fe0f33a5e4e1695d383a54165e89d63d89d611`. Both are built with their
ordinary Makefiles and GCC `-O2 -g`. Every process uses the same fixed
glibc 2.44 loader/runtime and must verify the actual allocation provider,
version, 1% or 5% budget, and normal completion.

## Questions

1. Do the ARM burst tails and whole-program `malloc-large` regressions
   also occur against v0.3.0 on the same current VM?
2. How much changes when recurring small-cache or large-chunk maintenance
   is suppressed, while retaining ordinary allocation mechanisms?
3. How much changes when initial mapped-block placement is removed?
4. Is time spent in allocation, payload writes, old-buffer deletion or
   later faults? Which slow paths occur in the tail calls?

## Uninstrumented controls

Every row runs at both 1% and 5%. The `same` profile uses the exact
`current.so` file again as a noise control.

| Family | Change from the current source |
| --- | --- |
| old | Unmodified released v0.3.0 |
| current | Unmodified current allocator |
| same | The identical current DSO again |
| line-hold | Suppress line maintenance and ended-arena release, resetting the existing skip counter |
| small-hold | Suppress idle scans and new-slab debt repayment, resetting skip/debt fields |
| all-hold | Combine line-hold and small-hold |
| plain-mmap | Skip initial coloring/huge-boundary mapped placement, keeping the ordinary mmap fallback |
| small-off | Bypass the new small-allocation path from startup |

These are interventions, not interchangeable definitions of “learning
off.” Small maintenance also visits line arenas. Maintenance suppression
changes retained memory, future refills and faults, and still keeps some
learner bookkeeping. `small-off` changes the allocator base. Normal
ownership, thread cleanup, ENOMEM recovery and explicit trim remain.

Setting `trim_overhead=0` would also switch tree/bin allocation routing
and still leave small-cache maintenance active. It is deliberately not
used as a purported learning-only control.

All transformations occur in temporary copies, require one exact match,
and retain source hashes, patches, build logs and DSO hashes. No diagnostic
threshold becomes a product parameter.

## Workloads and split diagnostics

The primary timing paths use the unchanged fixed `calls` executable for
tiny4, mix4, burst4, peak4, large1 and large4, plus the unchanged upstream
`malloc-large` binary. Call latency includes payload writes, with free
timed separately. `malloc-large` allocates and zeroes 2,000 blocks of
5–25 MiB, with 20 live slots and fixed seed 42.

Separate mechanistic runs use:

- A generated copy of `calls.c` that splits allocation from payload
  writes and records event-associated tail counts. It adds a clock and
  histogram storage, so its throughput and RSS are not official results.
- A C++ large workload that preserves the size/slot distributions and
  allocation → full zeroing → old-buffer deletion order. It times these
  phases separately and records minor faults around them. Resource reads,
  barriers and clocks perturb the workload. Calibration and unmeasured
  loop cost are reported, not silently subtracted.
- A separately built trace DSO with thread-local event bits. It performs
  no per-call clock reads, global atomic increments or log output. It is
  used only for mechanistic evidence, with unmodified old/current controls.

The split-large barriers force explicit allocation followed by zeroing.
The original binary may have different compiler transformations, such as
combining allocation and zeroing. Both disassemblies are retained. Check
the actual original calls before treating split timings as a decomposition
of its machine code.

An event marks entry or the explicitly labeled syscall outcome, not proof
that a learner updated its decision. Successful madvise does not prove an
instant RSS reduction. Tail-associated event populations can overlap and
include ties at the occupied quantile bin. Their actual population counts
are retained rather than assuming exactly one call in a thousand.

p99/p99.9/p99.99 need at least 1,000/10,000/100,000 samples in every
necessary pair. Unsupported split tails are NA. A 2,000-iteration large
diagnostic supports p99 but not p99.9 or p99.99.

## Pairing and validation

The workflow uses five native ARM VMs with THP `madvise`, matching the
competitor run, and five with THP `always` as a separate condition. Results
are not paired between different VMs or between THP modes. CPU, kernel,
image, page size, THP settings and memory metadata are saved.

Each VM runs twelve rounds. Odd rounds randomize profile order for each
workload. The next round reverses it. Arguments and seeds match within each
comparison. Tests run sequentially within a VM. The full grid has
1,848 invocations per VM: 1,344 primary uninstrumented measurements and
504 split/trace mechanistic measurements, separate from preflight checks.

Within a VM, take the median of twelve paired log ratios. Across the five
VM centers in a THP condition, use the mean and a two-sided Student t
interval with four degrees of freedom. Intervals are per-metric without
adjustment for multiple comparisons. Crossing 1 is inconclusive.

Before timing, all libraries pass provider/content checks. Missing or
wrong providers, mislabeled budgets, incomplete grids, bad time partitions,
unknown event labels and unsupported tails must be rejected. A synthetic
complete report is rendered before the full run. Every real result is
then revalidated against its raw output and planned invocation.

## Interpretation

An improvement under maintenance suppression implicates maintenance or
its downstream memory effects. It can come at the cost of more resident
memory. A remaining slowdown does not by itself prove all learning is
innocent. A placement-only improvement implicates mapped layout for that
workload. Trace absence/presence is conditional on the instrumented run.

Use the uninstrumented same-VM comparison to establish the actual version
regression. Use split timings, faults, RSS, control interventions and
event-associated tails together to narrow the mechanism. Do not replace
the product or claim a universal cause from a single faster diagnostic.

The [workflow](../../.github/workflows/diagnose-arm.yml) uploads raw output,
invocations, source/build provenance and the final report. It neither
updates `main` nor publishes a release.

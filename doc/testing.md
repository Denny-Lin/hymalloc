# Testing

[README](../README.md) · [Benchmarks](benchmarks.md) · [Legacy tests](../tests/LEGACY.md)

## v0.4.0 release checks

Fresh native builds and checks of the exact release archives are pending.
The release preparation targets Ubuntu 22.04, Ubuntu 24.04 and Debian 12 on
Linux x86-64 and ARM64. It also checks required glibc symbol versions,
archive contents and checksums. Completed jobs will be linked in
[the release notes](releases/v0.4.0.md) before publication.

The earlier correctness and performance results below measured
`0.3.1-dev`, using src tree `9262a9773761689e1f516fc783a7a18c4f9532f4`.
v0.4.0 retains the allocator algorithms and updates version metadata.
Those earlier jobs are not claimed as new executions of the v0.4.0 matrix.

## Allocator validation before the version update

Correctness-test source: `9e0dc81c557ca264c908a6e9ac49bbdbf4187630`.
[Completed GitHub run](https://github.com/Denny-Lin/hymalloc/actions/runs/52235444016).
Its `src` tree, `9262a9773761689e1f516fc783a7a18c4f9532f4`, is identical
to the source used in the current competitor comparison. The comparison
also runs provider, content and harness checks, but is not a new execution
of the full correctness matrix below.

The matrix uses Ubuntu 24.04 on two architectures: x86-64 and ARM64.
Each architecture has four configurations:

| Configuration | CPUs | Transparent huge pages | Overcommit mode |
| --- | ---: | --- | --- |
| Single CPU | 1 | always | 0 |
| Two CPUs | 2 | madvise | 0 |
| Four CPUs | 4 | always | 0 |
| Strict | 4 | madvise | 2, ratio 80% |

All eight configurations completed without new failures. Each log contains
78 passed and 18 known failures. Those failures are six tests of the retired
bin policy, repeated in three outer modes. Their old heap-layout assertions
are no longer applicable; they remain visible rather than being counted as
passing. The checker accepts only their exact previously observed diagnostics.

Some tests contain expected internal skips when a budget is disabled or
there are too few CPUs. The new failed-release cases had no internal skips.
These were normal builds, not new MALLOC_DEBUG results. Large-page-size
platforms were not newly executed in this matrix.

## Failed-release regression

The [before/after job](https://github.com/Denny-Lin/hymalloc/actions/runs/52235444016/job/161532586780)
runs the same executable against frozen `5629b26` and the corrected library.
The frozen version must return status 1 with each intended diagnostic:

- A failed probe touched a page that had actually been discarded.
- A failed release range was never retried after failure injection ended.

A crash, timeout or other error does not count as reproducing either bug.
The corrected library passed five cases at both 1% and 5%: injected failure,
partial progress, a real locked page, thread exit, and retry wrap past a
retained low chunk. All ten passed without skipping. The full matrix also
runs these cases through its three outer test modes.

The intentional-wrong-code job detected all 36 large-block mutations.

## Running the suite

```sh
make check
```

With the new allocator base, the six retired-policy tests still make
`make check` return failure. Use [the exact classification](../tests/LEGACY.md)
when reading the output. The GitHub checker rejects missing results,
unexpected diagnostics and failures in active-policy tests.

## Performance machines

The [current competitor run](https://github.com/Denny-Lin/hymalloc/actions/runs/52728191692)
uses five VMs per architecture: 2 architectures × 5 machines = 10 VMs.
Each VM runs all nine profiles, including both hymalloc budgets, for twelve
balanced rounds. It uses Ubuntu 24.04 and transparent huge
pages in `madvise` mode. x86-64 hosts use AMD EPYC CPUs and ARM64 hosts use
Neoverse-N2 CPUs. These are measurements on two architectures, not ten
supported platforms. The methods and results are in [Benchmarks](benchmarks.md).

The later [same-VM v0.3.0 comparison](https://github.com/Denny-Lin/hymalloc/actions/runs/52816446078)
uses three VMs per architecture, including two Neoverse-N2 and one
Neoverse-V3 on ARM64. All six measurement jobs and their provider/content
checks succeeded. Its 12,960 measured records and all 8,208 summary metrics
were independently checked offline. It is a smaller, separate batch from
the ten-VM competitor comparison and does not replace it.

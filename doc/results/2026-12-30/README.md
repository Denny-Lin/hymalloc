# Recorded comparison data: 2026-12-30

[Methods and results](../../benchmarks.md) · [GitHub run](https://github.com/Denny-Lin/hymalloc/actions/runs/52728191692)

Candidate: hymalloc 0.3.1-dev, commit
`1a31336231584314f4dc2a7aeabef39bb3d1e3a9`, src tree
`9262a9773761689e1f516fc783a7a18c4f9532f4`.
This is the development branch, not the released v0.3.0 library.

## Files

| File | Contents |
| --- | --- |
| [x86-64.md](x86-64.md) | All 11 call and 15 program workloads on x86-64, including the repeated glibc control |
| [arm64.md](arm64.md) | The same full workload tables on ARM64 |
| [overview.md](overview.md) | The original CI headline report and direct burst4 comparisons with confidence intervals |
| [report.json](report.json) | The unmodified CI report, including all summary metrics, per-run sample-count ranges, confidence intervals, bundle manifests and machines |
| [summaries.csv](summaries.csv) | Every numeric summary metric in report.json, including unavailable rows |
| [measurements.csv](measurements.csv) | All 28,350 per-invocation numeric observations, including 270 warmups |
| [metadata.json](metadata.json) | Each host's plan, CPU, kernel, image, memory, THP state, bundle manifest and original artifact ZIP hashes |
| [losing-calls.csv](losing-calls.csv) | Every direct call comparison whose 95% interval indicates lower throughput or longer latency |
| [losing-fixed-work.csv](losing-fixed-work.csv) | Every fixed-work program whose paired elapsed-time interval is above the reference |
| [audit.json](audit.json) | Offline verification record, including 1,920 independently recomputed direct metrics |

The CSV observations include whole-process elapsed and CPU seconds, peak
RSS in KiB, minor faults, exit status, call counts, per-run quantiles in ns,
reported program rates and the actual hymalloc startup budget. Warmups
have no order position. Call rows have a separate measured worker interval
`calls_elapsed_s` and aggregate `allocation_rate`. Whole-process time is
`elapsed_s`.

The program-reported `reported_value` units are operations/s for both
Larson variants, frees/s for xmalloc-testN and operations per summed
measured worker-second for rptestN. The last is not OS CPU efficiency.

Summary `ratio` is profile/reference. Higher is better for throughput and
fixed-work speed. Lower is better for latency, CPU and RSS. Unavailable
values stay empty in CSV and have an explicit reason. Fixed-work speed
uses inverse elapsed time. Its absolute aggregate value is an index,
not operations/s. No combined workload speedup is inferred from call
quantiles.

The losing-case files contain per-metric intervals without adjustment for
multiple comparisons. An interval including 1 is inconclusive, not proof
of equal performance. There is no single winner count across unrelated
workloads and metrics.

## Raw execution output

Full stdout, stderr, invocation arguments, settings and launcher output
remain in the ten `competitors-results-*` artifacts of the linked run.
Their raw ZIP hashes are recorded in metadata.json. GitHub currently sets
these artifacts to expire on **2027-03-30**. The numeric observations,
summary JSON and machine metadata above remain in this repository after
that expiry. They do not include the raw program stdout or stderr.

All ten artifact ZIPs were also saved locally during verification. The
independent audit checked 28,350 raw records and recomputed all 1,920
direct summary metrics without executing a benchmark locally.

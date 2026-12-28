# Allocator comparisons

[README](../README.md) · [Published release measurements](history/v0.3.0.md)

## What decides the result

1. Throughput and tail latency, including p99 and p99.9.
2. Memory footprint at comparable work, with retention and reuse costs visible.
3. CPU cost and time to return pages, as supporting measurements.

The comparison targets are glibc, Google TCMalloc, jemalloc and mimalloc.
Default and background-release configurations must be labeled separately.
A new matched comparison for the development base is being prepared;
there is no verified current-base victory over these allocators yet.

Use the same workload, machine and input for each allocator. Verify that
the intended allocator actually handles allocation, retain every run and
compare paired repetitions across multiple machines. Report losses and
inconclusive results along with improvements. Latency that includes payload
writes must be labeled allocation + write, rather than pure malloc time.

## Google research

[Adaptive Huge-Page Subrelease for Non-moving Memory Allocators in
Warehouse-Scale Computers](https://research.google/pubs/adaptive-hugepage-subrelease-for-non-moving-memory-allocators-in-warehouse-scale-computers/)
(ISMM 2021) studies the tradeoff between huge-page coverage and returning
unused memory. Its production-fleet throughput result is not a score that
can be compared directly with an isolated benchmark on different hardware.
Use the open-source Google TCMalloc implementation for matched experiments,
and the paper as a reference for policy and measurement design.

Google TCMalloc and gperftools TCMalloc are different implementations.
The historical RC1 table used gperftools 2.15 minimal; it is not a benchmark
of Google's current allocator.

## Published data

[The archive](history/v0.3.0.md) keeps the v0.3.0 release experiments,
including the RC1 comparison with other allocators, exact versions,
conditions, tradeoffs and raw CSV links. Those results retain their original
version labels. Self-version comparisons are regression evidence, not the
headline competitor comparison.

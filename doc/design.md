# Design and limitations

[README](../README.md) · [Usage](usage.md) · [Benchmarks](benchmarks.md)

## Active allocator paths

- Small allocations use thread-local caches backed by slabs in
  [`small.c`](../src/small.c). The allocator learns how much cached memory
  to retain and when idle slabs can be released, including after threads end.
- Larger heap chunks use address-ordered trees in
  [`malloc.c`](../src/glibc/malloc/malloc.c). Allocation favors low addresses
  so idle high ranges can be released. The line policy learns retention
  from usage history, measured release-and-reuse costs and repeated peaks.
- Predicted reuse can cause the allocator to retain or prepare pages before
  the next peak. Maintenance runs during allocator activity, without a
  background timer thread.
- Release ranges follow the existing large-page boundaries. Retention is
  adaptive; not every threshold or release-unit size is learned. Search the
  source for `TO LEARN:` for the remaining fixed choices.

The old bin-based `trim_*` policy is disabled in this base. Its per-chunk
records cannot share the same free-chunk storage as the active line-tree
metadata. The released v0.3.0 policy is described in its
[historical documentation](history/v0.3.0.md).

Failed releases remain pending. A retry pass visits other eligible chunks
before returning to a failed range; failed probes do not contribute a
release-and-refault sample. The [regression test](testing.md#failed-release-regression)
covers these cases.

## Limits

- There is no RSS ceiling or direct memory-pressure controller. Retention
  and prefaulting can use more memory to reduce later faults.
- Completely idle programs have no timer-driven return. Both large frees
  and some small-allocator slow paths can drive maintenance, but a program
  without further allocator activity can retain pages until it resumes or
  explicitly calls `malloc_trim`.
- The budget is a target, not a single-call latency guarantee. System calls,
  page faults, scheduler delays and other threads can cause longer stalls.
  This base has no hard 1 ms arena-lock bound.
- Large-page policies can increase RSS and make sparse writes more expensive.
  Their benefits depend on the CPU, kernel and access pattern; check the
  [measured tradeoffs](benchmarks.md).
- Use startup preloading or normal linking. Late `dlopen` is not a supported
  way to switch an already-running program's allocator or mix ownership.
- Multithreaded `fork` can deadlock if another thread allocates while holding
  a glibc lock that `fork` also needs. The standalone library takes arena
  locks in a fork handler before glibc's internal lock sequence.

## Source and license

`src/glibc` is derived from glibc 2.44. `src/small.c` supplies the new
small-block allocator; `src/compat` and `src/hymalloc.c` expose it as a
separate library. The separate [glibc branch](https://github.com/Denny-Lin/hymalloc/tree/glibc)
contains the in-tree integration work; it is not the same implementation
as this standalone development base.

See [Authors](../AUTHORS) and [LGPL-2.1-or-later](../LICENSE).

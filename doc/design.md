# Design and limitations

This document describes the released v0.3.0 allocator.
[README](../README.md) · [Usage](usage.md)

## How it works

- Free chunks of at least 64 KiB record when they became available.
  Each arena tracks how long pages stayed free before reuse.
- Each active arena uses the cost of bringing pages back and the
  observed reuse times to choose a delay. It can make an early
  decision, then updates the delay about once a second.
- If the delay prevents fresh measurements for eight active windows,
  the arena can try returning some pages early to measure their cost
  on reuse. When large frees arrive in bursts, it can split a scan
  across calls.
- After a pause, an arena can give the program time to reuse a batch
  before scanning again. Continued reuse can extend that wait within
  the one-second window.
- A large `free` can return whole pages with `MADV_DONTNEED`. The
  arena uses recent costs per page to size each step. Later calls
  can continue where a previous scan stopped within a block. Unused
  budget can accumulate for up to ten seconds. An explicit
  `malloc_trim` bypasses the wait.

## Limits

- No background thread runs a timer. If large frees stop, pages can
  stay resident until a later large `free` or `malloc_trim`.
- A workload change can take several cycles to learn. A trial can
  miss a large chunk if the estimated cost of bringing it back exceeds
  the available credit or one second of the budget.
- The budget is a target per arena. Bookkeeping and effects on other
  threads can add work. A scan aims for at most 1 ms under the lock,
  but a single `madvise` can run longer. Reusing released pages costs
  page faults.
- Preload the library at startup or link against it. Loading it later
  with `dlopen` is unsupported.
- In a multithreaded process, `fork` can deadlock if another thread
  allocates while holding a glibc lock that `fork` also needs. The
  standalone library takes the arena locks in a fork handler.

## Source and license

`src/glibc` contains the allocator from glibc 2.44 with the idle page
release changes. `src/compat` and `src/hymalloc.c` let it run as a
separate library. The [glibc branch](https://github.com/Denny-Lin/hymalloc/tree/glibc)
tracks the integration work separately.


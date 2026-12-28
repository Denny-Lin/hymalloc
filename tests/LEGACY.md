# Tests of the retired bin policy

The `base-test` branch uses the `line_*` address trees for large free chunks
and the `small_*` learners for slabs. The old `trim_*` bin policy is disabled.
Enabling both would give two different metadata layouts to the same chunks.

These six programs still target that retired policy:

| Program | Assumption that no longer holds |
| --- | --- |
| `tst-trim-overhead` | A small guard separates heap chunks and a larger trigger returns at the same address. |
| `tst-trim-overhead-mlock` | The same heap layout and trigger, followed by the old scan timing. |
| `tst-trim-resume` | The same layout and the old first-free resume rule. |
| `tst-trim-segments` | The guard immediately follows the chunk, followed by the old segment cost estimator. |
| `tst-trim-join` | The guard immediately follows the chunk, followed by the old join estimator. |
| `tst-trim-walk` | Equal-stride chunks in one large bin, followed by a bin-specific scan order. |

Each runs in three outer modes, accounting for the 18 recorded failures.
Small guards now normally come from slabs, so they do not impose that heap
layout. Changing only their size would not make the later policy assertions
applicable to the new allocator.

The sources remain available. `check-base.py` accepts only their exact
previously observed layout failures, with status 1. Missing results,
different assertions, crashes, and failures in other programs still fail
the workflow. A green workflow with these exceptions is not an all-pass
`make check` result.

`tst-line-release` covers failure bookkeeping and retry progress on the
active large-chunk path, including a locked page, a partial failed probe,
an ended arena, and a retry pass that encounters a retained low chunk.
Its before/after workflow requires the frozen allocator to fail with the
intended diagnostic and the corrected allocator to pass. The existing
`tst-small*` programs cover the active slab learners. These tests do not
make the retired policy assertions meaningful again.

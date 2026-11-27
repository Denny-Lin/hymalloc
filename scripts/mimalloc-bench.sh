#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Run the benchmarks that come with mimalloc-bench
# (https://github.com/daanx/mimalloc-bench) against an upstream and a
# patched glibc build tree, made with glibc-build.sh.
#
# Usage: mimalloc-bench.sh MIMALLOC_BENCH_DIR UPSTREAM_VOLUME
#                          PATCHED_VOLUME ROUNDS PROCS
#
# MIMALLOC_BENCH_DIR is a checkout of mimalloc-bench.  PROCS is the
# number of threads of the multi-threaded tests.  The output is
# described in mimalloc-bench-run.sh.

set -eu

if [ $# -ne 5 ]; then
  echo "usage: $0 MIMALLOC_BENCH_DIR UPSTREAM_VOLUME PATCHED_VOLUME" \
       "ROUNDS PROCS" >&2
  exit 2
fi

repo=$(cd "$(dirname "$0")/.." && pwd)
mb=$(cd "$1" && pwd)

docker run --rm \
  -v "$mb/bench":/mb:ro \
  -v "$repo/scripts":/scripts:ro \
  -v "$2":/upstream:ro \
  -v "$3":/patched:ro \
  hymalloc-build \
  sh /scripts/mimalloc-bench-run.sh "$4" "$5"

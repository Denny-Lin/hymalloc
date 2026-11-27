#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Run all benchmarks against an upstream and a patched glibc build tree
# and write the raw output and summaries to OUT_DIR.
#
# Usage: run-all.sh UPSTREAM_VOLUME PATCHED_VOLUME OUT_DIR [ROUNDS]
#
# peak-then-steady runs ROUNDS times (default 5) per configuration.
# learning-phases runs once per configuration for each of three pairs
# of reuse gaps, chosen so that no single malloc_trim period suits all
# of them:
#
#   a   20 ms and 1.5 s
#   b   300 ms and 3 s
#   c   5 ms and 500 ms

set -eu

if [ $# -lt 3 ]; then
  echo "usage: $0 UPSTREAM_VOLUME PATCHED_VOLUME OUT_DIR [ROUNDS]" >&2
  exit 2
fi

repo=$(cd "$(dirname "$0")/.." && pwd)
upstream=$1
patched=$2
out=$3
rounds=${4:-5}
mkdir -p "$out"

"$repo/scripts/bench.sh" "$upstream" "$patched" "$rounds" \
  > "$out/peak-then-steady.csv" 2> "$out/peak-then-steady-cycles.csv"
"$repo/scripts/summarize-bench.py" "$out/peak-then-steady.csv" \
  > "$out/peak-then-steady.md"

# learning NAME BENCH_ARGS...
learning ()
{
  name=$1
  shift
  "$repo/scripts/learning.sh" "$upstream" "$patched" "$@" \
    > "$out/learning-$name.csv"
  awk -f "$repo/scripts/summarize-learning.awk" "$out/learning-$name.csv" \
    > "$out/learning-$name-summary.csv"
}

learning a -f 20 -s 1500 -d 8
learning b -f 300 -s 3000 -d 12
learning c -f 5 -s 500 -d 6

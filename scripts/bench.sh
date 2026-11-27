#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Run bench/peak-then-steady.c against an upstream and a patched glibc
# build tree, made with glibc-build.sh.
#
# Usage: bench.sh UPSTREAM_VOLUME PATCHED_VOLUME ROUNDS [BENCH_ARGS...]
#
# Prints one CSV line per run.  Each round runs every configuration
# once.

set -eu

if [ $# -lt 3 ]; then
  echo "usage: $0 UPSTREAM_VOLUME PATCHED_VOLUME ROUNDS [BENCH_ARGS...]" >&2
  exit 2
fi

repo=$(cd "$(dirname "$0")/.." && pwd)
upstream=$1
patched=$2
rounds=$3
shift 3

# run VOLUME TUNABLES LABEL [BENCH_ARGS...]
run ()
{
  volume=$1
  tunables=$2
  label=$3
  shift 3
  "$repo/scripts/run-bench.sh" "$volume" "$tunables" peak-then-steady \
    -l "$label" "$@"
}

echo "label,total_s,steady_ops_per_s,steady_rss_mb,max_rss_mb"
for r in $(seq "$rounds"); do
  run "$upstream" "" upstream "$@"
  run "$patched" "" patched-off "$@"
  run "$patched" glibc.malloc.trim_overhead=10 patched-1% "$@"
  run "$patched" glibc.malloc.trim_overhead=50 patched-5% "$@"
  run "$upstream" "" trim-every-100ms -t 100 "$@"
  run "$upstream" "" trim-every-1000ms -t 1000 "$@"
done

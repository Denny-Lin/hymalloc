#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Run bench/learning-phases.c against an upstream and a patched glibc
# build tree, and print one CSV line per cycle.
#
# Usage: learning.sh UPSTREAM_VOLUME PATCHED_VOLUME [BENCH_ARGS...]

set -eu

if [ $# -lt 2 ]; then
  echo "usage: $0 UPSTREAM_VOLUME PATCHED_VOLUME [BENCH_ARGS...]" >&2
  exit 2
fi

repo=$(cd "$(dirname "$0")/.." && pwd)
upstream=$1
patched=$2
shift 2

# run VOLUME TUNABLES LABEL [BENCH_ARGS...]
run ()
{
  volume=$1
  tunables=$2
  label=$3
  shift 3
  "$repo/scripts/run-bench.sh" "$volume" "$tunables" learning-phases \
    -l "$label" "$@"
}

echo "label,phase,cycle,time_s,rss_before_reuse_mb,released_pct,\
release_ms,realloc_ms,resident_pct,free_ms"
run "$upstream" "" upstream "$@"
run "$patched" "" patched-off "$@"
run "$patched" glibc.malloc.trim_overhead=10 patched-1% "$@"
run "$patched" glibc.malloc.trim_overhead=50 patched-5% "$@"
run "$upstream" "" trim-every-10ms -t 10 "$@"
run "$upstream" "" trim-every-100ms -t 100 "$@"
run "$upstream" "" trim-every-1000ms -t 1000 "$@"

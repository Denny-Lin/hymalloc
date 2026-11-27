#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Run bench/peak-then-steady.c against an upstream and a patched glibc
# build tree, made with glibc-build.sh.
#
# Usage: bench.sh UPSTREAM_VOLUME PATCHED_VOLUME ROUNDS [BENCH_ARGS...]
#
# Prints one CSV line per run on standard output, and the lines that
# the benchmark prints for each cycle on standard error.  Each round
# runs every configuration once, starting with a different one each
# round, so that the order does not favor any configuration.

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

# config N [BENCH_ARGS...]: run configuration N.
nconfigs=6
config ()
{
  n=$1
  shift
  case $n in
    0) run "$upstream" "" upstream "$@" ;;
    1) run "$patched" "" patched-off "$@" ;;
    2) run "$patched" glibc.malloc.trim_overhead=10 patched-1% "$@" ;;
    3) run "$patched" glibc.malloc.trim_overhead=50 patched-5% "$@" ;;
    4) run "$upstream" "" trim-every-100ms -t 100 "$@" ;;
    5) run "$upstream" "" trim-every-1000ms -t 1000 "$@" ;;
  esac
}

echo "label,total_s,steady_ops_per_s,steady_rss_mb,end_rss_mb,max_rss_mb,\
minflt"
for r in $(seq "$rounds"); do
  for i in $(seq 0 $((nconfigs - 1))); do
    config $(((i + r) % nconfigs)) "$@"
  done
done

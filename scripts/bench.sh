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
  docker run --rm \
    -v "$repo/bench":/bench:ro \
    -v "$volume":/build \
    -e GLIBC_TUNABLES="$tunables" \
    hymalloc-build \
    sh -c '
      gcc -O2 -pthread -o /tmp/bench /bench/peak-then-steady.c
      # testrun.sh does not switch a program that was not linked against
      # the build tree, so run it through the dynamic linker of the build.
      libs=/build:/build/math:/build/elf:/build/dlfcn:/build/nss:/build/nis
      libs=$libs:/build/rt:/build/resolv:/build/mathvec:/build/support
      libs=$libs:/build/misc:/build/debug:/build/nptl
      LD_TRACE_LOADED_OBJECTS=1 /build/elf/ld.so --library-path "$libs" \
        /tmp/bench | grep -q "=> /build/libc.so.6" \
        || { echo "not using the built libc" >&2; exit 1; }
      /build/elf/ld.so --library-path "$libs" /tmp/bench "$@"
    ' sh -l "$label" "$@"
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

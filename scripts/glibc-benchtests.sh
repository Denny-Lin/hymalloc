#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Run the malloc benchmarks of glibc (benchtests/bench-malloc-simple and
# bench-malloc-thread) in an upstream and a patched build tree, made
# with glibc-build.sh from the same sources as each tree.
#
# Usage: glibc-benchtests.sh UPSTREAM_SRC UPSTREAM_VOLUME PATCHED_SRC
#                            PATCHED_VOLUME ROUNDS OUT_DIR
#
# The JSON output of each run goes to OUT_DIR/ROUND/CONFIG/.  Each round
# runs every configuration once, starting with a different one.

set -eu

if [ $# -ne 6 ]; then
  echo "usage: $0 UPSTREAM_SRC UPSTREAM_VOLUME PATCHED_SRC PATCHED_VOLUME" \
       "ROUNDS OUT_DIR" >&2
  exit 2
fi

repo=$(cd "$(dirname "$0")/.." && pwd)
upstream_src=$1
upstream=$2
patched_src=$3
patched=$4
rounds=$5
out=$6

# bench ROUND CONFIG SRC VOLUME TUNABLES
bench ()
{
  dir="$out/$1/$2"
  mkdir -p "$dir"
  GLIBC_TUNABLES=$5 "$repo/scripts/glibc-build.sh" "$3" "$4" \
    bench BENCHSET="malloc-simple malloc-thread" > "$dir/make.log" 2>&1
  docker run --rm -v "$4":/build:ro hymalloc-build \
    sh -c 'cd /build/benchtests && tar -cf - bench-malloc-*.out' \
    | tar -xf - -C "$dir"
}

nconfigs=4
config ()
{
  case $2 in
    0) bench "$1" upstream "$upstream_src" "$upstream" "" ;;
    1) bench "$1" patched-off "$patched_src" "$patched" "" ;;
    2) bench "$1" patched-1% "$patched_src" "$patched" \
	 glibc.malloc.trim_overhead=10 ;;
    3) bench "$1" patched-5% "$patched_src" "$patched" \
	 glibc.malloc.trim_overhead=50 ;;
  esac
}

for r in $(seq "$rounds"); do
  for i in $(seq 0 $((nconfigs - 1))); do
    config "$r" $(((i + r) % nconfigs))
  done
done

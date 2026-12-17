#!/bin/sh
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# A longer comparison using the programs in bench/ with the malloc
# of the C library, malloc_trim (0) each second, libhymalloc at 1% and
# 5%, jemalloc, tcmalloc, the C library with a low mmap threshold and
# mimalloc with both default and immediate purging.
# Each run prints its result lines prefixed with the round, the test and
# the configuration, then a row count and "ROUND TEST CONFIG exit N".
# Build the library with make first. scripts/compare-summary.py prints
# the medians.
#
# Usage: compare.sh > out.txt
#
# JEMALLOC, TCMALLOC and MIMALLOC give the shared libraries to preload;
# they default to the packages libjemalloc2 and libtcmalloc-minimal4 of
# Debian and Ubuntu, and a configuration whose library is not found is
# skipped.  mimalloc can be built from its source tree with
#
#   cc -O3 -DNDEBUG -DMI_MALLOC_OVERRIDE -fPIC -shared -Iinclude \
#     -o libmimalloc.so src/static.c -lpthread
#
# See BENCHMARKS.md for the shorter runs used in the release table.

set -eu
export LC_ALL=C

# A caller using a replacement allocator must still get a libc baseline.
unset LD_PRELOAD GLIBC_TUNABLES MALLOC_MMAP_THRESHOLD_ MALLOC_TRIM_THRESHOLD_ \
      MALLOC_TOP_PAD_ MALLOC_MMAP_MAX_ MALLOC_ARENA_MAX MALLOC_ARENA_TEST \
      MALLOC_PERTURB_ MALLOC_CHECK_ MIMALLOC_PURGE_DELAY

top=$(cd "$(dirname "$0")/.." && pwd)
lib=$top/libhymalloc.so
if [ ! -f "$lib" ]; then
  echo "$0: build libhymalloc.so with make first" >&2
  exit 1
fi
find_lib () { ls /usr/lib/*/"$1" /usr/lib/"$1" 2>/dev/null | head -n 1; }
jemalloc=${JEMALLOC:-$(find_lib libjemalloc.so.2)}
tcmalloc=${TCMALLOC:-$(find_lib libtcmalloc_minimal.so.4)}
mimalloc=${MIMALLOC:-}

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for b in peak-then-steady learning-phases many-arenas; do
  ${CC:-cc} -O2 -Wall -pthread -o "$tmp/$b" "$top/bench/$b.c"
done

configs="libc trim-1s hy1 hy5"
[ -f "$jemalloc" ] && configs="$configs jemalloc"
[ -f "$tcmalloc" ] && configs="$configs tcmalloc"
configs="$configs mmap64k"
[ -n "$mimalloc" ] && [ -f "$mimalloc" ] && configs="$configs mimalloc mi-purge0"
echo "configurations: $configs"
failed=0

run () # round test config
{
  i=$1 t=$2 c=$3
  case $t in
    p) set -- "$tmp/peak-then-steady" -s 30 ;;
    l) set -- "$tmp/learning-phases" ;;
    a) set -- "$tmp/learning-phases" -f 300 ;;
    m) set -- "$tmp/many-arenas" -n 8 -p 256 -s 30 ;;
  esac
  status=0
  case $c in
    libc) "$@" > "$tmp/out" 2>&1 || status=$? ;;
    trim-1s) "$@" -t 1000 > "$tmp/out" 2>&1 || status=$? ;;
    hy1) HYMALLOC_VERBOSE=1 LD_PRELOAD=$lib \
	   GLIBC_TUNABLES=glibc.malloc.trim_overhead=10 \
	   "$@" > "$tmp/out" 2>&1 || status=$? ;;
    hy5) HYMALLOC_VERBOSE=1 LD_PRELOAD=$lib \
	   GLIBC_TUNABLES=glibc.malloc.trim_overhead=50 \
	   "$@" > "$tmp/out" 2>&1 || status=$? ;;
    jemalloc) LD_PRELOAD=$jemalloc "$@" > "$tmp/out" 2>&1 || status=$? ;;
    tcmalloc) LD_PRELOAD=$tcmalloc "$@" > "$tmp/out" 2>&1 || status=$? ;;
    mmap64k) MALLOC_MMAP_THRESHOLD_=65536 "$@" > "$tmp/out" 2>&1 \
	       || status=$? ;;
    mimalloc) LD_PRELOAD=$mimalloc "$@" > "$tmp/out" 2>&1 || status=$? ;;
    mi-purge0) MIMALLOC_PURGE_DELAY=0 LD_PRELOAD=$mimalloc \
		 "$@" > "$tmp/out" 2>&1 || status=$? ;;
  esac
  rows=$(awk '/^run,/ { n++ } END { print n + 0 }' "$tmp/out")
  sed "s|^|$i $t $c |" "$tmp/out"
  echo "$i $t $c results $rows"
  echo "$i $t $c exit $status"
  if [ "$status" -ne 0 ] || [ "$rows" -eq 0 ] ||
     grep -q 'cannot be preloaded' "$tmp/out"; then
    failed=1
  fi
}

for i in 1 2 3; do
  for c in $configs; do run $i p $c; done
  [ $i -le 2 ] || continue
  for c in $configs; do run $i l $c; run $i a $c; done
  for c in $configs; do run $i m $c; done
done
exit "$failed"

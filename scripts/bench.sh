#!/bin/sh
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Run the programs in bench/ with the malloc of the C library, and with
# libhymalloc off, at a 1% budget and at a 5% budget, one after the
# other in each round, and print their result lines prefixed with the
# round, the program and the configuration.  Build the library with
# make first.
#
# Usage: bench.sh [ROUNDS]

set -eu

rounds=${1:-3}
top=$(cd "$(dirname "$0")/.." && pwd)
lib=$top/libhymalloc.so
if [ ! -f "$lib" ]; then
  echo "$0: build libhymalloc.so with make first" >&2
  exit 1
fi

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for b in peak-then-steady learning-phases; do
  ${CC:-cc} -O2 -Wall -pthread -o "$tmp/$b" "$top/bench/$b.c"
done

for i in $(seq "$rounds"); do
  for b in peak-then-steady learning-phases; do
    for c in libc off 1% 5%; do
      case $c in
	libc) preload=; tunables= ;;
	off) preload=$lib; tunables=glibc.malloc.trim_overhead=0 ;;
	1%) preload=$lib; tunables=glibc.malloc.trim_overhead=10 ;;
	5%) preload=$lib; tunables=glibc.malloc.trim_overhead=50 ;;
      esac
      # The exit status is not lost in a pipe: the output goes to a file
      # first, and a run that fails stops the script.
      status=0
      LD_PRELOAD=$preload GLIBC_TUNABLES=$tunables "$tmp/$b" \
	> "$tmp/out" 2>&1 || status=$?
      sed "s|^|$i $b $c |" "$tmp/out"
      if [ $status -ne 0 ]; then
	echo "$0: $b ($c) failed with status $status" >&2
	exit 1
      fi
    done
  done
done

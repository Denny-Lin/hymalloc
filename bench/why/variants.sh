#!/bin/sh
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# variants.sh BIN BENCH OUT NAME=LIBRARY...: run cfrac, which nearly only depends
# on the fast ways of malloc and free, with each LIBRARY and with versions of this
# source in which one thing of these ways is different.  The times go to OUT, as
# those of run.py, and the instructions and cycles to OUT/count, where the
# processor counts them.  BENCH is mimalloc-bench/bench.
set -e
bin=$1 bench=$2 out=$3
shift 3

variant () {
  mkdir -p "variants/$1"
  cp -R Makefile src "variants/$1"
  if test -n "$2"; then
    sed -i "$2" "variants/$1/src/small.c"
    if cmp -s src/small.c "variants/$1/src/small.c"; then exit 1; fi
  fi
  make -C "variants/$1" CFLAGS="-O2 -g $3" libhymalloc.so > /dev/null
}
variant same
variant no-prefetch 's/^  __builtin_prefetch (top\[-1\], 1);$//'
variant prefetch-if-block 's/^  __builtin_prefetch (top\[-1\], 1);$/  if (top[-1] != NULL) __builtin_prefetch (top[-1], 1);/'
variant no-double-free-check 's/ || __glibc_unlikely (top\[-1\] == mem))$/)/'
variant class-with-branch '/^small_class (size_t bytes)$/,/^}/s/^  size_t n = bytes - 1;$/  size_t n = bytes - 1; if (n < 128) return n >> 4;/'
variant align-functions '' -falign-functions=64

arms="$* new=libhymalloc.so"
for v in variants/*; do
  arms="$arms ${v#variants/}=$v/libhymalloc.so"
done
objdump -d --no-show-raw-insn libhymalloc.so | awk '/^[0-9a-f]+ <(malloc|free)>:/ {p=1} /^$/ {p=0} p' > "$out/code"
if ! ./count "$PWD/libhymalloc.so" /bin/true | grep -q 'cycles -1'; then
  for arm in $arms; do
    echo "${arm%%=*} $(FEW=1 ./count "$PWD/${arm#*=}" "$bin/cfrac" 17545186520507317056371138836327483792789528)"
  done > "$out/count"
fi
TESTS=cfrac python3 bench/programs/run.py "$bench" "$bin" 12 7401 4 $arms > "$out/output" 2> "$out/errors"
for arm in $arms; do
  python3 bench/programs/report.py "$out/output" "$out/errors" new | sed -n "/^time_s: ${arm%%=*} against/,/^\$/p"
done

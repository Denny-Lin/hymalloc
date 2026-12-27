#!/bin/sh
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# variants.sh BIN BENCH LIBRARY...: let the processor count the instructions and
# cycles of programs that only depend on the fast ways of malloc and free, with
# each LIBRARY and with versions of this source in which one thing of these ways
# is different.  BENCH is mimalloc-bench/bench.  Prints nothing where the
# processor does not count.
set -e
bin=$1 bench=$2
shift 2

FEW=1 ./count "$PWD/libhymalloc.so" /bin/true | grep -q 'cycles -1' && exit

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
variant align-functions '' -falign-functions=64
variant align-all '' '-falign-functions=64 -falign-jumps=32 -falign-loops=32'

for lib in "$@" libhymalloc.so variants/*/libhymalloc.so; do
  echo "$lib"
  echo "  cfrac $(FEW=1 ./count "$PWD/$lib" "$bin/cfrac" 17545186520507317056371138836327483792789528)"
  echo "  espresso $(FEW=1 ./count "$PWD/$lib" "$bin/espresso" "$bench/espresso/largest.espresso")"
  echo "  alloc-test1 $(FEW=1 ./count "$PWD/$lib" "$bin/alloc-test" 1)"
done

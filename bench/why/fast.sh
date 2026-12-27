#!/bin/sh
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# fast.sh BIN BENCH OUT NAME=LIBRARY...: compare the fast ways of malloc and free
# with each LIBRARY and with versions of this source that get more of the next
# block into the cache, in programs and in loads of calls.c.  Those with random
# sizes also show what a branch costs that the processor cannot expect.  The
# times go to OUT and OUT/calls, for combine.py; what the processor counts for
# cfrac, where it does, to OUT/count.  BENCH is mimalloc-bench/bench.
set -e
bin=$1 bench=$2 out=$3
shift 3
mkdir -p "$out/calls"

variant () {
  mkdir -p "variants/$1"
  cp -R Makefile src "variants/$1"
  sed -i "s/^  __builtin_prefetch (top\[-1\], 1);\$/  $2/" "variants/$1/src/small.c"
  if cmp -s src/small.c "variants/$1/src/small.c"; then exit 1; fi
  make -C "variants/$1" libhymalloc.so > /dev/null
}
variant if-block 'if (top[-1] != NULL) __builtin_prefetch (top[-1], 1);'
variant two-lines 'if (top[-1] != NULL) { __builtin_prefetch (top[-1], 1); if (class >= 8) __builtin_prefetch ((char *) top[-1] + 64, 1); }'

arms="new=libhymalloc.so $* if-block=variants/if-block/libhymalloc.so two-lines=variants/two-lines/libhymalloc.so"
if ! ./count "$PWD/libhymalloc.so" /bin/true | grep -q 'cycles -1'; then
  for arm in $arms; do
    echo "${arm%%=*} $(FEW=1 ./count "$PWD/${arm#*=}" "$bin/cfrac" 17545186520507317056371138836327483792789528)"
  done > "$out/count"
fi
TESTS=cfrac,espresso,alloc-test1,larsonN python3 bench/programs/run.py \
  "$bench" "$bin" 12 7601 4 $arms > "$out/output" 2> "$out/errors"
sed "s/^loads = .*/loads = [('tiny', 1), ('mix', 1), ('burst', 4), ('peak', 1)]/; /^         ('burst', 4), ('peak', 1)/d; /^         ('large', 4), ('mapped'/d" \
  bench/programs/calls.py > variants/calls.py
python3 variants/calls.py "$bin" 12 7602 $arms > "$out/calls/output" 2> "$out/calls/errors"

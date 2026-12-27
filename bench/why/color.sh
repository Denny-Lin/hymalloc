#!/bin/sh
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# color.sh BIN OUT OLD: is the load burst of calls.c with 4 threads slow because
# all slabs start at multiples of 64 KiB, so that the blocks in use of all sizes
# compete for the same part of the cache?  Compare with a version in which the
# first block of each size starts at another distance, and with the library OLD.
# The times go to OUT/calls, for combine.py.
set -e
bin=$1 out=$2 old=$3
mkdir -p variants/color "$out/calls"
cp -R Makefile src variants/color
sed -i 's/^      size_t start = size & -size;$/      size_t start = size \& -size; start += ALIGN_UP (c * 1856 % 24576, start); blocks -= (start + size - 1) \/ size;/' \
  variants/color/src/small.c
if cmp -s src/small.c variants/color/src/small.c; then exit 1; fi
make -C variants/color libhymalloc.so > /dev/null
sed "s/^loads = .*/loads = [('burst', 4), ('mix', 4), ('tiny', 4), ('burst', 1)]/; /^         ('burst', 4), ('peak', 1)/d; /^         ('large', 4), ('mapped'/d" \
  bench/programs/calls.py > variants/calls.py
grep -A2 '^loads' variants/calls.py
python3 variants/calls.py "$bin" 12 7501 new=libhymalloc.so same=libhymalloc.so \
  color=variants/color/libhymalloc.so old="$old" > "$out/calls/output" 2> "$out/calls/errors"

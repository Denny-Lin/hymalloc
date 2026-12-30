#!/usr/bin/env bash
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
# Run on GitHub after extracting the exact approved native competitor bundle.
set -euo pipefail
python3 bench/compare/prepare.py original bundle
{
  gcc --version
  g++ --version
  make --version
  uname -a
  printf '%s\n' 'CC=gcc CXX=g++ CFLAGS=-O2 -g LDFLAGS='
} > bundle/metadata/hymalloc-build-tools.txt
make CC=gcc CXX=g++ CFLAGS='-O2 -g' LDFLAGS= libhymalloc.so \
  2>&1 | tee bundle/metadata/hymalloc-build.log
cp libhymalloc.so bundle/lib/libhymalloc.so
cp Makefile bundle/metadata/hymalloc-Makefile
gcc -O2 -Wall -Wextra -Werror -fPIC -shared -o bundle/lib/verify.so \
  bench/compare/verify.c -ldl -pthread
readelf -d bundle/lib/libhymalloc.so > bundle/metadata/libhymalloc.so.dynamic
readelf --dyn-syms -W bundle/lib/libhymalloc.so > bundle/metadata/libhymalloc.so.symbols
python3 bench/compare/prepare.py seal bundle
python3 bench/compare/check.py bundle build-check
tar -czf competitors-bundle.tar.gz bundle

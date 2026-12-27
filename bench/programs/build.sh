#!/bin/sh
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# build.sh SOURCE BIN: build the programs of mimalloc-bench, whose folder
# bench is SOURCE, and the helpers of run.py and calls.py into BIN.

set -eu
here=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$2"
bin=$(cd "$2" && pwd)
gcc -O2 -Wall -Wextra -Werror -static -o "$bin/one" "$here/one.c"
gcc -O2 -Wall -Wextra -Werror -o "$bin/prep" "$here/prep.c"
gcc -O2 -Wall -Wextra -Werror -fno-builtin -pthread -o "$bin/calls" \
  "$here/calls.c"
cd "$1"
# Build, as in bench/CMakeLists.txt of mimalloc-bench.
flags="-O3 -DNDEBUG -w"
gcc $flags -std=gnu89 -DNOMEMOPT=1 -o "$bin/cfrac" \
  $(for f in cfrac.c pops.c pconst.c pio.c pabs.c pneg.c pcmp.c podd.c \
	     phalf.c padd.c psub.c pmul.c pdivmod.c psqrt.c ppowmod.c \
	     atop.c ptoa.c itop.c utop.c ptou.c errorp.c pfloat.c pidiv.c \
	     pimod.c picmp.c primes.c pcfrac.c pgcd.c; do echo "cfrac/$f"; done) \
  -lm
gcc $flags -std=gnu89 -o "$bin/espresso" \
  $(for f in cofactor.c cols.c compl.c contain.c cubestr.c cvrin.c cvrm.c \
	     cvrmisc.c cvrout.c dominate.c equiv.c espresso.c essen.c exact.c \
	     expand.c gasp.c getopt.c gimpel.c globals.c hack.c indep.c \
	     irred.c main.c map.c matrix.c mincov.c opo.c pair.c part.c \
	     primes.c reduce.c rows.c set.c setc.c sharp.c sminterf.c \
	     solution.c sparse.c unate.c utility.c verify.c; do
      echo "espresso/$f"; done) -lm
gcc $flags -std=gnu89 -o "$bin/barnes" \
  $(for f in code.c code_io.c load.c grav.c getparam.c util.c; do
      echo "barnes/$f"; done) -lm
g++ $flags -std=c++17 -DCPP=1 -o "$bin/larson" larson/larson.cpp -lpthread
g++ $flags -std=c++17 -fsized-deallocation -DCPP=1 -DSIZED=1 \
  -o "$bin/larson-sized" larson/larson.cpp -lpthread
g++ $flags -std=c++17 -DBENCH=4 -o "$bin/alloc-test" \
  alloc-test/test_common.cpp alloc-test/allocator_tester.cpp -lpthread
g++ $flags -std=c++17 -o "$bin/cache-scratch" cache-scratch/cache-scratch.cpp \
  -lpthread
g++ $flags -std=c++17 -o "$bin/cache-thrash" cache-thrash/cache-thrash.cpp \
  -lpthread
gcc $flags -o "$bin/xmalloc-test" xmalloc-test/xmalloc-test.c -lpthread
g++ $flags -std=c++17 -o "$bin/malloc-large" malloc-large/malloc-large.cpp \
  -lpthread
gcc $flags -o "$bin/mstress" mstress/mstress.c -lpthread
gcc $flags -Irptest -o "$bin/rptest" rptest/rptest.c rptest/thread.c \
  rptest/timer.c -lpthread -lm

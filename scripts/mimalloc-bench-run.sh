#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Run inside the hymalloc-build container by mimalloc-bench.sh, with the
# bench directory of mimalloc-bench at /mb and the build trees at
# /upstream and /patched.
#
# Usage: mimalloc-bench-run.sh ROUNDS PROCS
#
# Builds the benchmarks whose sources come with mimalloc-bench, with the
# same options as its CMakeLists.txt, and prints one CSV line per run.
# sh6bench and sh8bench are left out, since their sources have to be
# downloaded separately.
#
#   round,test,config,time_s,elapsed_s,max_rss_kb,user_s,sys_s,minflt,status
#
# time_s is the elapsed time, except for larson and xmalloc-test, which
# run for a fixed time and print a relative time, as mimalloc-bench
# uses it.

set -eu

rounds=$1
procs=$2
bin=/tmp/mb
mkdir -p "$bin"
cd /mb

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

libs ()
{
  r=$1
  echo "$r:$r/math:$r/elf:$r/dlfcn:$r/nss:$r/rt:$r/resolv:$r/misc:$r/nptl"
}

# Make sure that each build tree runs with its own libc.
for root in /upstream /patched; do
  for b in cfrac larson; do
    LD_TRACE_LOADED_OBJECTS=1 "$root/elf/ld.so" \
      --library-path "$(libs $root)" "$bin/$b" > /tmp/trace.txt
    if ! grep -q "=> $root/libc.so.6" /tmp/trace.txt \
       || grep -q "not found" /tmp/trace.txt; then
      echo "$b does not run with $root/libc.so.6:" >&2
      cat /tmp/trace.txt >&2
      exit 1
    fi
  done
done

# Tests: name|binary|arguments|standard input.  The arguments are the
# ones of bench.sh in mimalloc-bench, with PROCS threads.
tests="cfrac|cfrac|17545186520507317056371138836327483792789528|
espresso|espresso|/mb/espresso/largest.espresso|
barnes|barnes||/mb/barnes/input
larsonN|larson|5 8 1000 5000 100 4141 $procs|
larsonN-sized|larson-sized|5 8 1000 5000 100 4141 $procs|
alloc-test1|alloc-test|1|
alloc-testN|alloc-test|$procs|
xmalloc-testN|xmalloc-test|-w $procs -t 5 -s 64|
cache-scratch1|cache-scratch|1 1000 1 2000000 $procs|
cache-scratchN|cache-scratch|$procs 1000 1 2000000 $procs|
cache-thrash1|cache-thrash|1 1000 1 2000000 $procs|
cache-thrashN|cache-thrash|$procs 1000 1 2000000 $procs|
malloc-large|malloc-large||
mstressN|mstress|$procs 50 25|
rptestN|rptest|$procs 0 1 2 500 1000 100 8 16000|"

configs="upstream|/upstream|
patched-off|/patched|
patched-1%|/patched|glibc.malloc.trim_overhead=10
patched-5%|/patched|glibc.malloc.trim_overhead=50"
nconfigs=4

echo "round,test,config,time_s,elapsed_s,max_rss_kb,user_s,sys_s,minflt,status"
for r in $(seq "$rounds"); do
  t=0
  echo "$tests" | while IFS='|' read -r name b args input; do
    t=$((t + 1))
    for i in $(seq 0 $((nconfigs - 1))); do
      # Start with a different configuration for each test and round.
      n=$(((i + r + t) % nconfigs + 1))
      line=$(echo "$configs" | sed -n "${n}p")
      config=${line%%|*}
      rest=${line#*|}
      root=${rest%%|*}
      tunables=${rest#*|}
      status=0
      /usr/bin/time -o /tmp/time.txt -f "%e %M %U %S %R" \
	env GLIBC_TUNABLES="$tunables" "$root/elf/ld.so" \
	--library-path "$(libs $root)" "$bin/$b" $args \
	< "${input:-/dev/null}" > /tmp/out.txt 2>&1 || status=$?
      set -- $(tail -1 /tmp/time.txt)
      elapsed=$1
      time=$elapsed
      case $name in
	larson*)
	  time=$(sed -n 's/.*relative time: \([0-9.]*\)s.*/\1/p' /tmp/out.txt) ;;
	xmalloc*)
	  time=$(sed -n 's/^rtime: \([0-9.]*\),.*/\1/p' /tmp/out.txt) ;;
      esac
      echo "$r,$name,$config,${time:-NA},$elapsed,$2,$3,$4,$5,$status"
    done
  done
done

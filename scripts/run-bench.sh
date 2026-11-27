#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Build one program from bench/ and run it against a glibc build tree
# made with glibc-build.sh.
#
# Usage: run-bench.sh BUILD_VOLUME TUNABLES PROGRAM [ARGS...]
#
# PROGRAM is the name of a file in bench/ without ".c".  TUNABLES is
# the value of GLIBC_TUNABLES, empty for none.  The program runs through
# the dynamic linker of the build tree, because testrun.sh does not
# switch a program that was not linked against the build tree.  The
# script fails if the program would not use the libc of the build tree.

set -eu

if [ $# -lt 3 ]; then
  echo "usage: $0 BUILD_VOLUME TUNABLES PROGRAM [ARGS...]" >&2
  exit 2
fi

repo=$(cd "$(dirname "$0")/.." && pwd)
volume=$1
tunables=$2
program=$3
shift 3

docker run --rm \
  -v "$repo/bench":/bench:ro \
  -v "$volume":/build \
  -e GLIBC_TUNABLES="$tunables" \
  hymalloc-build \
  sh -c '
    set -e
    program=$1
    shift
    gcc -O2 -Wall -pthread -o /tmp/bench "/bench/$program.c"
    libs=/build:/build/math:/build/elf:/build/dlfcn:/build/nss:/build/nis
    libs=$libs:/build/rt:/build/resolv:/build/mathvec:/build/support
    libs=$libs:/build/misc:/build/debug:/build/nptl
    LD_TRACE_LOADED_OBJECTS=1 /build/elf/ld.so --library-path "$libs" \
      /tmp/bench | grep -q "=> /build/libc.so.6" \
      || { echo "not using the built libc" >&2; exit 1; }
    exec /build/elf/ld.so --library-path "$libs" /tmp/bench "$@"
  ' sh "$program" "$@"

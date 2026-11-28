#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Copy the malloc sources, unchanged, from a glibc tree that has the
# patches of the glibc branch applied, into src/glibc, and record in
# src/glibc/SOURCE which glibc release and patches they come from.
#
# Usage: sync-glibc.sh [--check] GLIBC_DIR [REF]
#
# REF defaults to HEAD.  With --check, nothing is copied; the files that
# differ from REF are listed, and the exit status is 1 if there are any.

set -eu

FILES="
malloc/malloc.c
malloc/arena.c
malloc/morecore.c
malloc/hooks.c
malloc/malloc-internal.h
malloc/malloc.h
include/intprops.h
include/intprops-internal.h
include/libc-pointer-arith.h
sysdeps/nptl/malloc-machine.h
sysdeps/generic/malloc-machine.h
sysdeps/unix/sysv/linux/malloc-sysdep.h
sysdeps/generic/malloc-size.h
sysdeps/generic/malloc-alignment.h
sysdeps/generic/hugepages.h
sysdeps/generic/calloc-clear-memory.h
sysdeps/unix/sysv/linux/hugepages.c
"

check=0
if [ "${1:-}" = --check ]; then
  check=1
  shift
fi
if [ $# -lt 1 ] || [ $# -gt 2 ]; then
  echo "usage: $0 [--check] GLIBC_DIR [REF]" >&2
  exit 2
fi
glibc=$1
ref=${2:-HEAD}
dest=$(cd "$(dirname "$0")/.." && pwd)/src/glibc

status=0
for f in $FILES; do
  if [ $check = 1 ]; then
    if ! git -C "$glibc" show "$ref:$f" | cmp -s - "$dest/$f"; then
      echo "differs: $f"
      status=1
    fi
  else
    mkdir -p "$dest/$(dirname "$f")"
    git -C "$glibc" show "$ref:$f" > "$dest/$f"
  fi
done

if [ $check = 0 ]; then
  base=$(git -C "$glibc" describe --tags --abbrev=0 "$ref")
  {
    echo "Copied unchanged from $base with these patches of the glibc branch:"
    git -C "$glibc" log --reverse --format='  %s' "$base..$ref"
  } > "$dest/SOURCE"
fi
exit $status

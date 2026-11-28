#!/bin/sh
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Copy the malloc sources from a glibc tree that has the patches of the
# glibc branch applied into src/glibc, and record in src/glibc/SOURCE
# which glibc release and patches they come from.  The files are copied
# unchanged, except that each file that the patches change starts with
# a comment that lists the changes, with their dates and authors, as
# the GNU LGPL asks for.
#
# Usage: sync-glibc.sh [--check] GLIBC_DIR [REF]
#
# REF defaults to HEAD.  With --check, nothing is copied; the files that
# differ from what would be copied are listed, and the exit status is 1
# if there are any.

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
base=$(git -C "$glibc" describe --tags --abbrev=0 "$ref")

# Print file $1 as it is copied: as in REF, after the list of the
# changes since the release, if there are any.
copy ()
{
  changes=$(git -C "$glibc" log --reverse \
    --format='   %as %an <%ae>: %s' "$base..$ref" -- "$1")
  if [ -n "$changes" ]; then
    printf '/* Changed after %s:\n%s\n   See SOURCE in the top directory of these files.  */\n\n' \
      "$base" "$changes"
  fi
  git -C "$glibc" show "$ref:$1"
}

status=0
for f in $FILES; do
  if [ $check = 1 ]; then
    if ! copy "$f" | cmp -s - "$dest/$f"; then
      echo "differs: $f"
      status=1
    fi
  else
    mkdir -p "$dest/$(dirname "$f")"
    copy "$f" > "$dest/$f"
  fi
done

if [ $check = 0 ]; then
  {
    echo "Copied from $base with these patches of the glibc branch; the files"
    echo "that they change start with the list of the changes:"
    git -C "$glibc" log --reverse --format='  %s' "$base..$ref"
  } > "$dest/SOURCE"
fi
exit $status

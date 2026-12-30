#!/bin/bash
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
set -euo pipefail
test "${GITHUB_ACTIONS:-}" = true
repo=$(realpath "$1")
out=$(realpath "$2")
test "$(uname -m)" = "$3"
test "$(. /etc/os-release; echo "$ID:$VERSION_ID")" = ubuntu:22.04
git -c safe.directory="$repo" -C "$repo" diff --exit-code HEAD
git -c safe.directory="$repo" -C "$repo" diff --cached --exit-code
export SOURCE_DATE_EPOCH
SOURCE_DATE_EPOCH=$(git -c safe.directory="$repo" -C "$repo" show -s --format=%ct HEAD)
export TZ=UTC LANG=C LC_ALL=C
umask 022
mkdir -p "$out/metadata" /tmp/hymalloc-build
git -c safe.directory="$repo" -C "$repo" archive HEAD | tar xf - -C /tmp/hymalloc-build
cd /tmp/hymalloc-build
test "$(sed -n 's/^#define HYMALLOC_VERSION "\([^"]*\)"/\1/p' src/version.h)" = 0.4.0
{
  uname -a
  cat /etc/os-release
  getconf GNU_LIBC_VERSION
  gcc --version
  g++ --version
  make --version
  dpkg-query -W libc6 libc6-dev gcc g++ binutils
  printf 'SOURCE_DATE_EPOCH=%s\n' "$SOURCE_DATE_EPOCH"
  printf 'make -B CC=gcc CXX=g++ CFLAGS=-O2\ -g LDFLAGS= libhymalloc.so\n'
} > "$out/metadata/build-tools.txt"
make -j2 -B CC=gcc CXX=g++ CFLAGS='-O2 -g' LDFLAGS= libhymalloc.so 2>&1 | tee "$out/metadata/build.log"
strip --strip-debug libhymalloc.so
./libhymalloc.so > "$out/metadata/banner.txt"
grep -F 'hymalloc 0.4.0,' "$out/metadata/banner.txt"
grep -Fx '<https://github.com/Denny-Lin/hymalloc/issues>.' "$out/metadata/banner.txt"
python3 "$repo/tools/release/package.py" make --repo "$repo" --library "$PWD/libhymalloc.so" --output "$out"
python3 "$repo/tools/release/package.py" check --output "$out"

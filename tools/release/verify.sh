#!/bin/bash
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
set -euo pipefail
test "${GITHUB_ACTIONS:-}" = true
assets=$(realpath "$1")
logs=$(realpath "$2")
expected_machine=$3
test "$(uname -m)" = "$expected_machine"
case "$expected_machine" in x86_64) arch=x64 ;; aarch64) arch=arm64 ;; *) exit 1 ;; esac
mkdir -p "$logs"
ulimit -c 0
export TZ=UTC LANG=C LC_ALL=C
umask 022
{
  uname -a
  cat /etc/os-release
  getconf GNU_LIBC_VERSION
  gcc --version
  g++ --version
  dpkg-query -W libc6 libc6-dev gcc g++ binutils
} > "$logs/host.txt"
# The uploaded source archive supplies the verification implementation too.
python3 /release-tools/package.py check --output "$assets"
(cd "$assets"; sha256sum -c ./*.sha256)
tar xzf "$assets/hymalloc-v0.4.0-linux-$arch.tar.gz" -C /tmp
tar xzf "$assets/hymalloc-v0.4.0-source.tar.gz" -C /tmp
mv /tmp/hymalloc-0.4.0 /tmp/hymalloc-build
cd /tmp/hymalloc-build
export SOURCE_DATE_EPOCH
SOURCE_DATE_EPOCH=$(python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))["epoch"])' "$assets/release-manifest-$arch.json")
lib=/tmp/hymalloc-v0.4.0-linux-$arch/lib/libhymalloc.so
test "$(readlink "$lib")" = libhymalloc.so.0
test "$(readlink "$lib.0")" = libhymalloc.so.0.4.0
"$lib" > "$logs/banner.txt"
cmp "$logs/banner.txt" "$assets/metadata/banner.txt"
python3 tools/release/package.py audit --library "$lib" --output "$logs/shipped-audit"
cmp "$logs/shipped-audit/exports.txt" "$assets/metadata/exports.txt"
mkdir -p build
gcc -O2 -Wall -Wextra -Werror -fno-builtin -o build/release-provider tools/release/provider.c -ldl
provider () {
  local library=$1 suffix=$2
  for budget in default 10 50; do
    local tunable= percent=1.0
    if test "$budget" != default; then tunable=glibc.malloc.trim_overhead=$budget; fi
    if test "$budget" = 50; then percent=5.0; fi
    local log="$logs/provider-$suffix-$budget.log"
    timeout 60 env HYMALLOC_VERBOSE=1 LD_PRELOAD="$library" GLIBC_TUNABLES="$tunable" \
      build/release-provider "$library" > "$log" 2>&1
    test "$(grep -c '^hymalloc ' "$log")" -eq 1
    grep -Fx "hymalloc 0.4.0 by Hungyu Lin <dennylin0707@gmail.com>, https://github.com/Denny-Lin/hymalloc: release budget $percent%" "$log"
    grep -F 'provider and content passed; host glibc ' "$log"
  done
}
provider "$lib" shipped
# Never allow the Makefile to replace the packaged DSO during these tests.
cp "$lib" libhymalloc.so
status=0
timeout 5400 make -j2 -o libhymalloc.so check 2>&1 | tee "$logs/check.log" || status=$?
printf '%s\n' "$status" > "$logs/check.status"
python3 tests/check-base.py "$logs/check.log" "$status" | tee "$logs/classification.txt"
cmp libhymalloc.so "$lib"
# Build/install the exact source archive separately from the shipped-binary run.
make -j2 -B CC=gcc CXX=g++ CFLAGS='-O2 -g' LDFLAGS= libhymalloc.so 2>&1 | tee "$logs/source-build.log"
strip --strip-debug libhymalloc.so
python3 tools/release/package.py audit --library "$PWD/libhymalloc.so" --output "$logs/source-audit"
cmp "$logs/source-audit/exports.txt" "$assets/metadata/exports.txt"
./libhymalloc.so | cmp "$logs/banner.txt" -
if test "$(. /etc/os-release; echo "$ID:$VERSION_ID")" = ubuntu:22.04; then
  cmp libhymalloc.so "$lib"
  echo 'Public source reproduces the stripped release library byte-for-byte'
fi
make install DESTDIR=/tmp/release-install PREFIX=/usr
test "$(readlink /tmp/release-install/usr/lib/libhymalloc.so.0)" = libhymalloc.so.0.4.0
test "$(readlink /tmp/release-install/usr/lib/libhymalloc.so)" = libhymalloc.so.0
cmp libhymalloc.so /tmp/release-install/usr/lib/libhymalloc.so
provider /tmp/release-install/usr/lib/libhymalloc.so installed
printf 'PASS release compatibility %s %s\n' "$arch" "$(. /etc/os-release; echo "$ID:$VERSION_ID")" | tee "$logs/COMPLETE"

#!/bin/sh
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# run.sh LIBRARY TEST...: run each test with LIBRARY preloaded, once with
# glibc.malloc.trim_overhead=0, which turns the release off, once with
# 1000, so that idle free pages are released as soon as possible, and once
# with nothing set, as most programs run.
# A test that sets GLIBC_TUNABLES itself replaces these.  Exit status 77 means that
# the test is not supported here.

lib=$1
shift
pass=0
fail=0
unsupported=0
for t in "$@"; do
  for mode in off on default; do
    case $mode in
      on) tunables=glibc.malloc.trim_overhead=1000 ;;
      off) tunables=glibc.malloc.trim_overhead=0 ;;
      *) tunables= ;;
    esac
    out=$(GLIBC_TUNABLES=$tunables LD_PRELOAD=$lib timeout 1200 "$t" 2>&1)
    status=$?
    name="$(basename "$t") ($mode)"
    case $status in
      0) pass=$((pass + 1)); echo "PASS: $name"
         # Parts of a test that are not supported here.
         echo "$out" | grep 'unsupported:' | sed 's/^/  /' ;;
      77) unsupported=$((unsupported + 1)); echo "UNSUPPORTED: $name: $out" ;;
      *) fail=$((fail + 1)); echo "FAIL: $name (status $status)"; echo "$out" ;;
    esac
  done
done
echo "$pass passed, $fail failed, $unsupported unsupported"
[ $fail -eq 0 ]

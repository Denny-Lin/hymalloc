#!/bin/bash
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
set -euo pipefail
test "${GITHUB_ACTIONS:-}" = true
input=$(realpath "$1")
out=$(realpath "$2")
series=$3
arch=$4
test "$(. /etc/os-release; echo "$VERSION_CODENAME")" = "$series"
test "$(dpkg --print-architecture)" = "$arch"
case "$arch:$(uname -m)" in amd64:x86_64|arm64:aarch64) ;; *) exit 1 ;; esac
export LC_ALL=C LANG=C TZ=UTC
ulimit -c 0
mkdir -p "$out/metadata" /tmp/ppa-build
{
  uname -a
  cat /etc/os-release
  gcc --version
  g++ --version
  dpkg-query -W libc6 libc6-dev gcc g++ debhelper python3
} > "$out/metadata/host.txt"
python3 /tools/prepare.py check --output "$input"
cp "$input"/hymalloc_0.4.0.orig.tar.gz "$input"/hymalloc_0.4.0-1~ppa1~"$series"1.{dsc,debian.tar.xz} /tmp/ppa-build/
cd /tmp/ppa-build
dpkg-source -x hymalloc_0.4.0-1~ppa1~"$series"1.dsc source
cd source
python3 /tools/prepare.py source-match --archive "$input/hymalloc_0.4.0.orig.tar.gz" --source "$PWD"
dpkg-buildpackage -b -us -uc -j2 2>&1 | tee "$out/metadata/build.log"
cp debian/check.log "$out/metadata/check.log"
python3 /tools/prepare.py source-match --archive "$input/hymalloc_0.4.0.orig.tar.gz" --source "$PWD"
version=0.4.0-1~ppa1~${series}1
deb=/tmp/ppa-build/libhymalloc0_${version}_${arch}.deb
test -f "$deb"
test "$(dpkg-deb -f "$deb" Package)" = libhymalloc0
test "$(dpkg-deb -f "$deb" Version)" = "$version"
test "$(dpkg-deb -f "$deb" Architecture)" = "$arch"
test "$(dpkg-deb -f "$deb" Multi-Arch)" = same
dpkg-deb --info "$deb" > "$out/metadata/package-info.txt"
dpkg-deb --contents "$deb" > "$out/metadata/package-files.txt"
# Minimal images skip most documentation. Include this package's files
# so the integrity check covers the full installed package.
doc_filter='--path-include=/usr/share/doc/libhymalloc0/*'
dpkg "$doc_filter" -i "$deb"
triplet=$(dpkg-architecture -qDEB_HOST_MULTIARCH)
lib=/usr/lib/$triplet/libhymalloc.so.0
test "$(readlink "$lib")" = libhymalloc.so.0.4.0
test ! -e /usr/lib/$triplet/libhymalloc.so
test ! -e /etc/ld.so.preload
readelf --dyn-syms -W "$lib" > "$out/metadata/symbols.txt"
readelf -d "$lib" > "$out/metadata/dynamic.txt"
readelf -d "$lib" | grep -F 'Library soname: [libhymalloc.so.0]'
nm -D --defined-only --format=posix "$lib" | awk '{print $1}' | sort > "$out/metadata/exports.txt"
nm -D --defined-only --format=posix libhymalloc.so | awk '{print $1}' | sort > "$out/metadata/source-exports.txt"
cmp "$out/metadata/exports.txt" "$out/metadata/source-exports.txt"
# Debhelper may strip debug information or add packaging notes. Executable
# instructions must still match the library built from the tagged source.
readelf -x .text "$lib" > "$out/metadata/installed.text"
readelf -x .text libhymalloc.so > "$out/metadata/source.text"
cmp "$out/metadata/installed.text" "$out/metadata/source.text"
# Debian packaging removes execute permission from shared libraries.
# Run a private copy for the banner and preload the installed file below.
install -m 0700 "$lib" build/ppa-installed-banner
build/ppa-installed-banner > "$out/metadata/banner.txt"
./libhymalloc.so | cmp "$out/metadata/banner.txt" -
grep -F 'hymalloc 0.4.0,' "$out/metadata/banner.txt"
gcc -O2 -Wall -Wextra -Werror -fno-builtin -o build/ppa-provider tools/release/provider.c -ldl
for budget in default 10 50; do
  tunable= percent=1.0
  if test "$budget" != default; then tunable=glibc.malloc.trim_overhead=$budget; fi
  if test "$budget" = 50; then percent=5.0; fi
  log="$out/metadata/provider-$budget.log"
  timeout 60 env HYMALLOC_VERBOSE=1 LD_PRELOAD="$lib" GLIBC_TUNABLES="$tunable" \
    build/ppa-provider "$lib" > "$log" 2>&1
  test "$(grep -c '^hymalloc ' "$log")" -eq 1
  grep -Fx "hymalloc 0.4.0 by Hungyu Lin <dennylin0707@gmail.com>, https://github.com/Denny-Lin/hymalloc: release budget $percent%" "$log"
  grep -F 'provider and content passed; host glibc ' "$log"
done
HYMALLOC_VERBOSE=1 /bin/ls -d . >/dev/null 2> "$out/metadata/opt-in.log"
test ! -s "$out/metadata/opt-in.log"
dpkg -V libhymalloc0 2>&1 | tee "$out/metadata/dpkg-verify.txt"
test ! -s "$out/metadata/dpkg-verify.txt"
dpkg --purge libhymalloc0
test ! -e "$lib"
dpkg "$doc_filter" -i "$deb"
test "$(dpkg-query -W -f='${Version}' libhymalloc0)" = "$version"
cp "$deb" "$out/"
printf 'PASS %s %s %s: classified tests, source, installed provider, default/1%%/5%%, opt-in, purge/reinstall\n' \
  "$series" "$arch" "$version" | tee "$out/COMPLETE"

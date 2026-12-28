#!/usr/bin/env bash
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
# GitHub-only build of immutable competitors and a relocatable test bundle.
set -euo pipefail
root=$PWD
bundle=$root/bundle
metadata=$bundle/metadata
mkdir -p "$bundle/lib" "$bundle/runtime" "$bundle/input" "$bundle/bin" \
  "$metadata" "$bundle/licenses"
cp bench/compare/versions.json "$metadata/versions.json"
{
  gcc --version
  g++ --version
  cmake --version
  autoconf --version | head -1
  uname -a
} > "$metadata/build-tools.txt"

# Clang 19.1 includes the restrict-qualified member-function correction.
# Check it before the vendor builds and retain the native package identity.
clang_version=$(clang-19 -dumpversion)
case "$clang_version" in
  19.1.*) ;;
  *) echo "Expected native Clang 19.1, got $clang_version" >&2; exit 1 ;;
esac
{
  clang-19 --version
  clang-19 -dumpmachine
  clang++-19 -dumpmachine
  dpkg-query -W clang-19
  apt-cache policy clang-19
} > "$metadata/clang-package.txt"

# Check our helpers before spending time on the four vendor builds.
gcc -O2 -Wall -Wextra -Werror -static -o "$bundle/bin/measure" bench/compare/measure.c
gcc -O2 -Wall -Wextra -Werror -fPIC -shared -o "$bundle/lib/verify.so" \
  bench/compare/verify.c -ldl -pthread
gcc -O2 -Wall -Wextra -Werror -fno-builtin -pthread -o "$bundle/bin/stress" \
  bench/compare/stress.c
gcc -O2 -Wall -Wextra -Werror -fno-builtin -pthread -o "$bundle/bin/check-calls" \
  bench/programs/check-calls.c

# Sourceware is the canonical glibc source. Its 2.44 tag is not available
# from every mirror, so fetch the tag there and require the fixed commit.
git init vendor/glibc
git -C vendor/glibc remote add origin https://sourceware.org/git/glibc.git
git -C vendor/glibc fetch --depth=1 origin \
  refs/tags/glibc-2.44:refs/tags/glibc-2.44
git -C vendor/glibc checkout --detach c3a3a9808ad3ab4a3336836833f83288b672ccbf
python3 - <<'PY'
import json
from pathlib import Path
import subprocess
versions = json.loads(Path("bench/compare/versions.json").read_text())
for key, item in versions.items():
    path = "vendor/" + ("benchmarks" if key == "benchmarks" else key)
    actual = subprocess.check_output(["git", "-C", path, "rev-parse", "HEAD"], text=True).strip()
    if actual != item["commit"]:
        raise SystemExit(f"{key}: expected {item['commit']}, got {actual}")
    dirty = subprocess.check_output(["git", "-C", path, "status", "--porcelain"], text=True)
    if dirty:
        raise SystemExit(f"{key}: source checkout is dirty")
PY

mkdir -p build-glibc
prefix=$root/build-glibc/install
(
  cd build-glibc
  CFLAGS="-O2 -g" libc_cv_slibdir="$prefix/lib" libc_cv_rtlddir="$prefix/lib" \
    ../vendor/glibc/configure --prefix="$prefix" --libdir="$prefix/lib" \
      --disable-werror
  make -j"$(nproc)"
  make install
) 2>&1 | tee "$metadata/glibc-build.log"
cp build-glibc/config.log build-glibc/config.make "$metadata/"
# Only runtime DSOs are needed. Dereference install symlinks so the bundle
# does not refer to an absolute build-machine prefix after extraction.
cp -L "$prefix/lib/"*.so.* "$bundle/runtime/"
cp vendor/glibc/COPYING.LIB "$bundle/licenses/glibc-LGPL-2.1"

mkdir -p build-jemalloc
git -C vendor/jemalloc fetch --depth=1 origin \
  refs/tags/5.4.0:refs/tags/5.4.0
test "$(git -C vendor/jemalloc rev-parse '5.4.0^{commit}')" \
  = 7a34f18502e7b222724097cdcd499b437d189acc
# Out-of-tree discovery can inspect the enclosing benchmark repository.
# Derive the version in the verified vendor checkout instead.
jemalloc_version=$(git -C vendor/jemalloc describe --long --abbrev=40 --match=5.4.0)
test "$jemalloc_version" = 5.4.0-0-g7a34f18502e7b222724097cdcd499b437d189acc
(
  cd vendor/jemalloc
  autoconf
)
(
  cd build-jemalloc
  ../vendor/jemalloc/configure --prefix="$root/build-jemalloc/install" \
    --enable-shared --disable-static --with-version="$jemalloc_version"
  make -j"$(nproc)"
) 2>&1 | tee "$metadata/jemalloc-build.log"
cp -L build-jemalloc/lib/libjemalloc.so.2 "$bundle/lib/libjemalloc.so"
cp build-jemalloc/config.log "$metadata/jemalloc-config.log"
cp vendor/jemalloc/COPYING "$bundle/licenses/jemalloc"

cmake -S vendor/mimalloc -B build-mimalloc \
  -DCMAKE_BUILD_TYPE=Release -DMI_BUILD_SHARED=ON -DMI_BUILD_STATIC=OFF \
  -DMI_BUILD_OBJECT=OFF -DMI_BUILD_TESTS=OFF -DMI_OVERRIDE=ON \
  2>&1 | tee "$metadata/mimalloc-configure.log"
cmake --build build-mimalloc -j"$(nproc)" \
  2>&1 | tee "$metadata/mimalloc-build.log"
cp -L build-mimalloc/libmimalloc.so "$bundle/lib/libmimalloc.so"
cp build-mimalloc/CMakeCache.txt "$metadata/mimalloc-CMakeCache.txt"
cp vendor/mimalloc/LICENSE "$bundle/licenses/mimalloc"

# Keep the native GCC shared build for diagnosing its ARM rseq failure.
# Only the separately validated Clang build goes into the measured bundle.
CC=gcc CXX=g++ bash bench/programs/build-google.sh "$root/build-check/google-gcc"
CC=clang-19 CXX=clang++-19 bash bench/programs/build-google.sh "$bundle/lib"
cp vendor/google/LICENSE "$bundle/licenses/google-TCMalloc"
sh bench/programs/build.sh vendor/benchmarks/bench "$bundle/bin"
cp vendor/benchmarks/bench/espresso/largest.espresso "$bundle/input/"
cp vendor/benchmarks/bench/barnes/input "$bundle/input/barnes"
"$bundle/bin/check-calls"
for lib in "$bundle/lib/"*.so; do
  readelf -d "$lib" > "$metadata/$(basename "$lib").dynamic"
  readelf --dyn-syms -W "$lib" > "$metadata/$(basename "$lib").symbols"
done
python3 - <<'PY'
import hashlib
import json
from pathlib import Path
import platform
import subprocess
bundle = Path("bundle")
arch = platform.machine()
loader = {"x86_64": "ld-linux-x86-64.so.2", "aarch64": "ld-linux-aarch64.so.1"}[arch]
if not (bundle / "runtime" / loader).is_file():
    raise SystemExit("missing fixed glibc loader")
multiarch = subprocess.check_output(["gcc", "-print-multiarch"], text=True).strip()
manifest = {
    "schema": 1, "architecture": arch, "loader": "runtime/" + loader,
    "system_library_path": f"/usr/lib/{multiarch}:/lib/{multiarch}",
    "versions": json.loads((bundle / "metadata/versions.json").read_text()),
    "source_commit": subprocess.check_output(["git", "rev-parse", "HEAD"], text=True).strip(),
    "sha256": {},
}
for path in sorted(bundle.rglob("*")):
    if path.is_file():
        manifest["sha256"][str(path.relative_to(bundle))] = hashlib.sha256(path.read_bytes()).hexdigest()
(bundle / "manifest.json").write_text(json.dumps(manifest, indent=2, sort_keys=True) + "\n")
PY
python3 bench/compare/check.py bundle build-check
tar -czf competitors-bundle.tar.gz bundle

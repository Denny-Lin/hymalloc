#!/usr/bin/env bash
# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# build-google.sh [LIBDIR]: from the benchmark checkout root, build the pinned
# official Google TCMalloc as a dependency of our separate Bazel client.
# The workflow checks it out in vendor/google. The default output is
# lib/libgoogle_tcmalloc.so, shared by the default and background modes.

set -euo pipefail
if (( $# > 1 )); then
  echo "usage: $0 [LIBDIR]" >&2
  exit 2
fi

client=$(cd "$(dirname "${BASH_SOURCE[0]}")/google" && pwd)
root=$PWD
vendor=$root/vendor/google
tools=$root/build-tools
compiler_version=$("${CC:-cc}" --version)
work=$root/build-google
bazel_root=$tools/bazel-user-root
if [[ "$compiler_version" == *clang* ]]; then
  # Keep native toolchains in separate workspaces and repository caches.
  work=$root/build-google-clang
  bazel_root=$tools/bazel-user-root-clang
fi
revision=f9549571044cb9184e58ab0c4d1c06b2991802d8
bazel_version=9.4.0
bazelisk_version=v1.31.0

actual_revision=$(git -C "$vendor" rev-parse HEAD)
if [[ "$actual_revision" != "$revision" ]]; then
  echo "Google TCMalloc revision mismatch: $actual_revision (expected $revision)" >&2
  exit 1
fi
vendor_status=$(git -C "$vendor" status --porcelain --untracked-files=all)
if [[ -n "$vendor_status" ]]; then
  echo "Google TCMalloc checkout has local changes: $vendor" >&2
  exit 1
fi

mkdir -p -- "${1:-lib}" "$work" "$tools"
lib=$(cd "${1:-lib}" && pwd)
metadata=$lib/google-build-metadata
mkdir -p "$metadata"
cp "$client/MODULE.bazel" "$client/BUILD.bazel" "$client/probe.cc" "$work/"

# Install the fixed Bazelisk module without changing the system Go bin path.
GOBIN="$tools" go install "github.com/bazelbuild/bazelisk@$bazelisk_version"
go version -m "$tools/bazelisk" > "$metadata/bazelisk-go-module.txt"
export USE_BAZEL_VERSION=$bazel_version
export BAZELISK_HOME=$tools/bazelisk-cache

cd "$work"
bazel() {
  # No system, home, workspace, or vendor .bazelrc can inject a toolchain.
  # Batch mode leaves no Bazel server running during the measurements.
  # Bazel 9 requires its repository contents cache outside the main module.
  "$tools/bazelisk" --batch --ignore_all_rc_files \
    --output_user_root="$bazel_root" "$@"
}

# Keep the official C++ dialect and frame pointers for allocation profiling.
# PIC applies to the full dependency graph, not just the small probe wrapper.
options=(-c opt --jobs="$(nproc)" --cxxopt=-std=c++17 --copt=-fPIC
         --copt=-fno-omit-frame-pointer
         # Driver verbosity records the actual linker command without
         # changing the allocator's code or runtime settings.
         --linkopt=-v --lockfile_mode=update)
if [[ "$compiler_version" != *clang* ]]; then
  # This snapshot emits these GCC 13 warnings. Keep them visible without
  # promoting them to errors; Clang does not recognize all of these classes.
  options+=(--cxxopt=-Wno-error=attributes --cxxopt=-Wno-error=missing-attributes
            --cxxopt=-Wno-error=class-memaccess)
fi
{
  printf 'source_repository=https://github.com/google/tcmalloc\n'
  printf 'source_revision=%s\n' "$actual_revision"
  printf 'bazel_version=%s\nbazelisk_module_version=%s\n' \
    "$bazel_version" "$bazelisk_version"
  printf 'target=//:libgoogle_tcmalloc.so\n'
  printf 'build_option=%s\n' "${options[@]}"
  printf 'CC=%s\nCXX=%s\n' "${CC:-<unset>}" "${CXX:-<unset>}"
} > "$metadata/settings.txt"
{
  printf 'Native C compiler: %s\n' "${CC:-cc}"
  "${CC:-cc}" --version
  printf '\nNative C++ compiler: %s\n' "${CXX:-c++}"
  "${CXX:-c++}" --version
  printf '\nNative compiler targets:\n'
  "${CC:-cc}" -dumpmachine
  "${CXX:-c++}" -dumpmachine
} > "$metadata/compiler-versions.txt" 2>&1
{
  for linker in ld ld.bfd ld.gold ld.lld; do
    if command -v "$linker" >/dev/null 2>&1; then
      printf '\nLinker: %s\n' "$(command -v "$linker")"
      "$linker" --version
    fi
  done
} > "$metadata/installed-linkers.txt" 2>&1
bazel version 2>&1 | tee "$metadata/bazel-version.txt"
bazel build "${options[@]}" --verbose_failures //:libgoogle_tcmalloc.so \
  2>&1 | tee "$metadata/build.log"

# Preserve actual compile command lines as well as the native driver versions.
# This is Bazel's action graph, not a hand-maintained list of vendor sources.
bazel aquery "${options[@]}" --output=jsonproto --noinclude_artifacts \
  --include_param_files \
  'mnemonic("CppCompile", deps(//:libgoogle_tcmalloc.so))' \
  > "$metadata/compiler-actions.json"
if [[ "$compiler_version" == *clang* ]]; then
  # Use the integrated assembler's corrected AArch64 local-GOT handling.
  python3 - "$metadata/compiler-actions.json" <<'PY'
import json
from pathlib import Path
import sys
data = json.loads(Path(sys.argv[1]).read_text())
actions = [a for a in data["actions"] if a["mnemonic"] == "CppCompile"]
if not actions or any("-fno-integrated-as" in a["arguments"] for a in actions):
    raise SystemExit("Clang integrated assembler was not preserved")
PY
fi
bazel aquery "${options[@]}" --output=jsonproto --noinclude_artifacts \
  --include_param_files \
  'mnemonic("CppLink", deps(//:libgoogle_tcmalloc.so))' \
  > "$metadata/linker-actions.json"
test -s MODULE.bazel.lock
cp MODULE.bazel MODULE.bazel.lock BUILD.bazel probe.cc "$metadata/"
cp bazel-bin/libgoogle_tcmalloc.so "$lib/libgoogle_tcmalloc.so"
sha256sum "$lib/libgoogle_tcmalloc.so" > "$metadata/library.sha256"
readelf -SW "$lib/libgoogle_tcmalloc.so" > "$metadata/library.sections"
readelf -rW "$lib/libgoogle_tcmalloc.so" > "$metadata/library.relocations"
readelf -sW "$lib/libgoogle_tcmalloc.so" > "$metadata/library.symbols"
objdump -drwC "$lib/libgoogle_tcmalloc.so" > "$metadata/library.disassembly"
printf 'Built %s\n' "$lib/libgoogle_tcmalloc.so"

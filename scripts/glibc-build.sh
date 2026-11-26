#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Configure and build glibc inside the hymalloc-build image.
#
# Usage: glibc-build.sh SRC_DIR BUILD_VOLUME [MAKE_ARGS...]
#
# SRC_DIR is a glibc source tree on the host.  BUILD_VOLUME is a
# Docker volume that holds the build tree, so that the build runs on
# the Linux file system of the Docker VM.  Extra arguments are passed
# to make, for example "subdirs=malloc check".  GLIBC_TUNABLES, if set,
# is passed on, so that tests can run with tunables set.

set -eu

if [ $# -lt 2 ]; then
  echo "usage: $0 SRC_DIR BUILD_VOLUME [MAKE_ARGS...]" >&2
  exit 2
fi

src=$(cd "$1" && pwd)
volume=$2
shift 2

docker run --rm \
  -v "$src":/src:ro \
  -v "$volume":/build \
  -e GLIBC_TUNABLES \
  -w /build \
  hymalloc-build \
  sh -c '
    set -e
    if [ ! -f config.status ]; then
      /src/configure --prefix=/usr --enable-hardcoded-path-in-tests
    fi
    make -j"$(nproc)" "$@"
  ' sh "$@"

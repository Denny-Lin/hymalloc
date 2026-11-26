#!/bin/sh
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Fetch the glibc release that the patches are based on and apply the
# patches on a new branch.
#
# Usage: prepare-glibc.sh DIR

set -eu

if [ $# -ne 1 ]; then
  echo "usage: $0 DIR" >&2
  exit 2
fi

repo=$(cd "$(dirname "$0")/.." && pwd)
release=glibc-2.44
dir=$1

git clone --depth 1 --branch "$release" \
  https://sourceware.org/git/glibc.git "$dir"
git -C "$dir" switch -c hymalloc
git -C "$dir" am "$repo"/patches/"$release"/*.patch

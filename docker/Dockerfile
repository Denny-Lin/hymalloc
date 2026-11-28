# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
#
# Build environment for glibc with the hymalloc patches.
#
# The default base is plain Ubuntu 24.04.  An existing local image
# that is based on Ubuntu 24.04 can be used instead, so that its
# layers are shared:
#
#   docker build --build-arg BASE=<image> -t hymalloc-build docker
#
# If BASE is rebuilt later, rebuild this image too.  Otherwise it
# keeps the old BASE layers alive on disk.

ARG BASE=ubuntu:24.04
FROM ${BASE}

ENV DEBIAN_FRONTEND=noninteractive

# --no-upgrade leaves packages that BASE already has at their current
# versions and only installs what is missing.
RUN apt-get update \
    && apt-get install -y --no-install-recommends --no-upgrade \
       bison \
       build-essential \
       ca-certificates \
       gawk \
       gettext \
       git \
       python3 \
       texinfo \
    && rm -rf /var/lib/apt/lists/*

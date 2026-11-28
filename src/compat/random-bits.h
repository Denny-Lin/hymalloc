/* Low-quality random bits.
   Based on include/random-bits.h of glibc,
   Copyright (C) Free Software Foundation, Inc.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#ifndef _HYMALLOC_RANDOM_BITS_H
#define _HYMALLOC_RANDOM_BITS_H

#include <stdint.h>
#include <time.h>

static inline uint32_t
random_bits (void)
{
  struct timespec tv;
  clock_gettime (CLOCK_MONOTONIC, &tv);
  uint32_t ret = tv.tv_nsec ^ tv.tv_sec;
  ret ^= (ret << 24) | (ret >> 8);
  return ret;
}

#endif

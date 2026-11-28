/* Low-quality random bits, as include/random-bits.h of glibc.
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

/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   The functions of <stdbit.h> that malloc uses, for C libraries older
   than glibc 2.39, which have no <stdbit.h>.  */

#if !defined HYMALLOC_OWN_STDBIT && __has_include_next (<stdbit.h>)
# include_next <stdbit.h>
#elif !defined HYMALLOC_STDBIT_H
# define HYMALLOC_STDBIT_H

static inline unsigned int
stdc_count_ones (unsigned long long x)
{
  return __builtin_popcountll (x);
}

static inline unsigned int
stdc_bit_width (unsigned long long x)
{
  return x == 0 ? 0 : 8 * sizeof x - __builtin_clzll (x);
}

static inline _Bool
stdc_has_single_bit (unsigned long long x)
{
  return x != 0 && (x & (x - 1)) == 0;
}

/* Callers make sure that the result fits.  */
static inline unsigned long long
stdc_bit_ceil (unsigned long long x)
{
  return x <= 1 ? 1 : 2ull << (stdc_bit_width (x - 1) - 1);
}

#endif

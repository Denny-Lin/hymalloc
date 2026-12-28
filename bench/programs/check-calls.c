/* Check the actual histogram and quantile functions without timing a load.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */
#define main benchmark_main
#include "calls.c"
#undef main
#include <assert.h>

int
main (void)
{
  threads = 1;
  assert (quantile (0, 100) == -1);
  /* Two separated populations.  The tail is in the slower one.  */
  for (int i = 0; i < 1000; i++)
    note (&w[0].m, i < 998 ? 100 : 1000);
  assert (quantile (0, 100) == bin_value (bin_of (100)));
  assert (quantile (0, 1000) == bin_value (bin_of (1000)));
  assert (quantile (0, 10000) == bin_value (bin_of (1000)));
  /* Exactly one observation in the excluded tail.  */
  memset (w, 0, sizeof w);
  for (int i = 0; i < 1000; i++)
    note (&w[0].f, i < 999 ? 100 : 1000);
  assert (quantile (1, 1000) == bin_value (bin_of (100)));
  assert (quantile (1, 10000) == bin_value (bin_of (1000)));
  /* Merge counts across threads, including one with no observations.  */
  threads = 2;
  note (&w[1].m, 4000);
  assert (quantile (0, 100) == bin_value (bin_of (4000)));
  for (int i = 0; i < 1000; i++)
    note (&w[0].m, 40);
  assert (quantile (0, 1000) == bin_value (bin_of (40)));
  assert (quantile (0, 10000) == bin_value (bin_of (4000)));
  /* The bin approximation is bounded, also near powers of two.  */
  for (unsigned long ns = 1; ns < 10000000; ns = ns * 3 / 2 + 1)
    {
      double lower = bin_value (bin_of (ns));
      assert (lower <= ns && ns - lower <= ns / (double) STEPS);
    }
  puts ("histogram checks passed");
  return 0;
}

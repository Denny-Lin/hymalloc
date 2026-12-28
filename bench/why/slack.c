/* Check mappings with no, little and nearly a page of rounding space.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* Inspect the private mapped-chunk header as tst-huge-block does.  Hide the
   allocation bounds from the compiler for this intentional metadata read. */
static size_t
mapping_offset (void *mem)
{
  size_t *p = mem;
  __asm__ ("" : "+r" (p));
  return p[-2];
}

int
main (int argc, char **argv)
{
  long page = sysconf (_SC_PAGESIZE);
  if (page < 32 || argc != 2)
    return 2;
  const size_t spaces[] = { 0, 16, (size_t) page - 32 };
  unsigned char *p[32];
  for (size_t j = 0; j < sizeof spaces / sizeof spaces[0]; j++)
    {
      size_t n = (4UL << 20) - 3 * sizeof (size_t) - spaces[j];
      for (size_t i = 0; i < sizeof p / sizeof p[0]; i++)
        {
          p[i] = malloc (n);
          if (p[i] == NULL || malloc_usable_size (p[i]) < n)
            return 1;
          /* This diagnostic is for the 64-bit glibc-derived mapping header.
             No-prefix mappings must really use the original page extent. */
          if (strcmp (argv[1], "slack") == 0
              && (size_t) page == 4096
              && spaces[j] == 0 && mapping_offset (p[i]) != 0)
            return 1;
          memset (p[i], 7, n);
          p[i][malloc_usable_size (p[i]) - 1] = 7;
        }
      for (size_t i = 0; i < sizeof p / sizeof p[0]; i++)
        {
          unsigned char *q = realloc (p[i], n + page);
          if (q == NULL || q[0] != 7 || q[n - 1] != 7)
            return 1;
          q[n + page - 1] = 9;
          p[i] = realloc (q, n - page);
          if (p[i] == NULL || p[i][0] != 7 || p[i][n - page - 1] != 7
              || malloc_usable_size (p[i]) < n - page)
            return 1;
          p[i][malloc_usable_size (p[i]) - 1] = 7;
          free (p[i]);
        }
    }
  return 0;
}

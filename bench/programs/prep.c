/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   prep MB: ask for MB of memory in huge pages, so that the system joins
   free pages, and give it back.  Prints how much came as huge pages.  */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

int
main (int argc, char **argv)
{
  if (argc != 2)
    return 2;
  size_t huge = (size_t) 2 << 20, n = (size_t) atol (argv[1]) << 20;
  char *p = mmap (NULL, n + huge, PROT_READ | PROT_WRITE,
		  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (p == MAP_FAILED)
    return 1;
  p = (char *) (((size_t) p + huge - 1) & -huge);
  madvise (p, n, MADV_HUGEPAGE);
  for (size_t i = 0; i < n; i += 4096)
    p[i] = 1;
  char line[256];
  FILE *f = fopen ("/proc/self/smaps_rollup", "r");
  if (f == NULL)
    return 1;
  while (fgets (line, sizeof line, f) != NULL)
    if (strstr (line, "AnonHuge") != NULL)
      fputs (line, stdout);
  return 0;
}

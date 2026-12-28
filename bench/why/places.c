/* Print the layout of blocks without timing their use.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */
#define _GNU_SOURCE
#include <inttypes.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

int
main (int argc, char **argv)
{
  if (argc != 3)
    return 2;
  size_t size = strtoull (argv[1], NULL, 10);
  unsigned count = strtoul (argv[2], NULL, 10);
  void *p[256];
  long page = sysconf (_SC_PAGESIZE);
  if (page <= 0 || size == 0 || count == 0 || count > 256)
    return 2;
  printf ("page,%ld\nindex,address,page_offset,usable\n", page);
  for (unsigned i = 0; i < count; i++)
    {
      p[i] = malloc (size);
      if (p[i] == NULL)
	return 1;
      printf ("%u,%" PRIxPTR ",%zu,%zu\n", i, (uintptr_t) p[i],
	      (size_t) ((uintptr_t) p[i] % (size_t) page),
	      malloc_usable_size (p[i]));
    }
  for (unsigned i = 0; i < count; i++)
    free (p[i]);
  return 0;
}

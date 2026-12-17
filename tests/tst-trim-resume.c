/* Allow a new batch to reuse free pages before releasing the rest.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <stdint.h>
#include <sys/mman.h>

enum { NBLOCKS = 4 };

/* Check a page well inside each block, beyond the free chunk record
   and the pages used by the initial cost probe.  */
static int
resident (const uintptr_t *addr, size_t ps)
{
  int count = 0;
  for (int i = 0; i < NBLOCKS; ++i)
    {
      uintptr_t page = (addr[i] + 16 * ps) & -ps;
      unsigned char bit;
      CHECK (mincore ((void *) page, ps, &bit) == 0);
      count += bit & 1;
    }
  return count;
}

int
main (int argc, char **argv)
{
  (void) argc;
  rerun_with_tunables (argv, "glibc.malloc.trim_overhead=50:"
                       "glibc.malloc.mmap_threshold=16777216");
  check_hymalloc ();
  const size_t ps = getpagesize ();
  const size_t size = 32 * ps;
  uintptr_t addr[NBLOCKS];
  void *blocks[NBLOCKS + 2], *guards[NBLOCKS + 2];

  /* Two extra blocks trigger free without having to allocate again.
     The guards keep the blocks separate and away from the top.  */
  for (int i = 0; i < NBLOCKS + 2; ++i)
    {
      blocks[i] = xmalloc (size);
      memset (address_of (blocks[i]), 1, size);
      guards[i] = xmalloc (64);
    }
  for (int i = 0; i < NBLOCKS; ++i)
    {
      addr[i] = (uintptr_t) address_of (blocks[i]);
      free (blocks[i]);
    }
  CHECK (resident (addr, ps) == NBLOCKS);

  /* Reuse a block after a pause longer than the maximum delay.
     The first free should leave the other blocks available.  */
  CHECK (sleep (3) == 0);
  void *p = xmalloc (size);
  int reused = 0;
  for (int i = 0; i < NBLOCKS; ++i)
    if ((uintptr_t) p == addr[i])
      reused = 1;
  CHECK (reused);
  memset (p, 2, size);
  free (blocks[NBLOCKS]);
  CHECK (resident (addr, ps) == NBLOCKS);

  /* A later free must still be able to release the unused blocks.  */
  CHECK (sleep (2) == 0);
  free (blocks[NBLOCKS + 1]);
  CHECK (resident (addr, ps) == 1);
  for (size_t i = 0; i < size; ++i)
    CHECK (((volatile unsigned char *) p)[i] == 2);
  free (p);
  for (int i = 0; i < NBLOCKS + 2; ++i)
    free (guards[i]);
  return 0;
}

/* Allow a new batch to reuse free pages before releasing the rest.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <stdint.h>
#include <sys/mman.h>

enum { NBLOCKS = 4, BLOCK_PAGES = 32 };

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
  const size_t size = BLOCK_PAGES * ps;
  const size_t trigger_size = size + ps;
  uintptr_t addr[NBLOCKS];
  void *blocks[NBLOCKS + 2], *guards[NBLOCKS + 2];

  /* The last trigger is larger so that allocating it again cannot
     take one of the blocks whose residency we measure.  The guards
     keep the blocks separate and away from the top.  */
  for (int i = 0; i < NBLOCKS + 2; ++i)
    {
      size_t bytes = i == NBLOCKS + 1 ? trigger_size : size;
      blocks[i] = xmalloc (bytes);
      memset (address_of (blocks[i]), 1, bytes);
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

  /* Later frees must release the unused blocks.  A scan can yield
     between blocks or within a block.  Keep checking the same pages
     and require the reused block to retain its contents.  */
  CHECK (sleep (2) == 0);
  void *trigger = blocks[NBLOCKS + 1];
  uintptr_t expected = (uintptr_t) address_of (trigger);
  for (int attempt = 1; ; ++attempt)
    {
      free (trigger);
      int left = resident (addr, ps);
      CHECK (left >= 1);
      if (left == 1)
        break;
      if (attempt == NBLOCKS * BLOCK_PAGES)
        FAIL ("%d blocks still resident after %d frees", left, attempt);
      trigger = xmalloc (trigger_size);
      CHECK ((uintptr_t) trigger == expected);
      CHECK (usleep (10000) == 0);
    }
  for (size_t i = 0; i < size; ++i)
    CHECK (((volatile unsigned char *) p)[i] == 2);
  free (p);
  for (int i = 0; i < NBLOCKS + 2; ++i)
    free (guards[i]);
  return 0;
}

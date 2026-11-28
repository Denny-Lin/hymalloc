/* Idle free pages are released, as tst-malloc-trim-overhead of the
   glibc branch.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <stdint.h>
#include <sys/mman.h>

/* Number of pages in each block.  The mmap threshold is set high enough
   that the blocks come from the heap.  */
#define BLOCK_PAGES 32
#define NBLOCKS 4

/* Bytes at each end of a block left out of the checks, to stay clear of
   the chunk header and of the record that a free chunk keeps.  */
#define BLOCK_MARGIN 128

static size_t
resident_pages (char *start, size_t length)
{
  uintptr_t ps = getpagesize ();
  uintptr_t first = ((uintptr_t) start + ps - 1) & -ps;
  uintptr_t end = ((uintptr_t) start + length) & -ps;
  size_t n = (end - first) / ps;
  unsigned char vec[BLOCK_PAGES];

  CHECK (n > 0 && n <= BLOCK_PAGES);
  if (mincore ((void *) first, end - first, vec) != 0)
    FAIL ("mincore: %s", strerror (errno));
  size_t resident = 0;
  for (size_t i = 0; i < n; i++)
    resident += vec[i] & 1;
  return resident;
}

int
main (int argc, char **argv)
{
  (void) argc;
  rerun_with_tunables (argv, "glibc.malloc.trim_overhead=1000:"
		       "glibc.malloc.mmap_threshold=4194304");
  check_hymalloc ();

  size_t size = BLOCK_PAGES * getpagesize ();
  char *blocks[NBLOCKS];
  void *guards[NBLOCKS];

  /* A small allocation after each block keeps the blocks from merging
     with each other or with the top chunk.  The last block is only
     freed to give free a chance to release idle pages.  */
  for (int i = 0; i < NBLOCKS; i++)
    {
      blocks[i] = xmalloc (size);
      memset (blocks[i], 1, size);
      guards[i] = xmalloc (16);
    }
  char *addr[NBLOCKS];
  for (int i = 0; i < NBLOCKS - 1; i++)
    {
      addr[i] = address_of (blocks[i]);
      free (blocks[i]);
    }

  for (int i = 0; i < NBLOCKS - 1; i++)
    CHECK (resident_pages (addr[i] + BLOCK_MARGIN,
			   size - 2 * BLOCK_MARGIN) > 0);

  /* Wait for longer than the longest trim delay.  */
  sleep (3);
  free (blocks[NBLOCKS - 1]);

  for (int i = 0; i < NBLOCKS - 1; i++)
    {
      size_t r = resident_pages (addr[i] + BLOCK_MARGIN,
				 size - 2 * BLOCK_MARGIN);
      if (r != 0)
	FAIL ("block %d still has %zu resident pages", i, r);
    }

  /* The released memory can be used again.  */
  for (int i = 0; i < NBLOCKS; i++)
    {
      blocks[i] = xmalloc (size);
      memset (blocks[i], 2, size);
    }
  for (int i = 0; i < NBLOCKS; i++)
    {
      free (blocks[i]);
      free (guards[i]);
    }
  return 0;
}

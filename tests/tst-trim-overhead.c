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
  size_t trigger_size = size + getpagesize ();
  char *blocks[NBLOCKS];
  void *guards[NBLOCKS];

  /* A small allocation after each block keeps the blocks from merging
     with each other or with the top chunk.  Make the trigger larger
     so it cannot reuse one of the blocks being checked.  */
  for (int i = 0; i < NBLOCKS; i++)
    {
      size_t bytes = i == NBLOCKS - 1 ? trigger_size : size;
      blocks[i] = xmalloc (bytes);
      memset (address_of (blocks[i]), 1, bytes);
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

  /* An eligible block may still need several scans.  Give free up to
     one opportunity per page and require every target page to go.  */
  CHECK (sleep (3) == 0);
  void *trigger = blocks[NBLOCKS - 1];
  uintptr_t expected = (uintptr_t) address_of (trigger);
  for (int attempt = 1; ; ++attempt)
    {
      free (trigger);
      size_t left = 0;
      for (int i = 0; i < NBLOCKS - 1; ++i)
        left += resident_pages (addr[i] + BLOCK_MARGIN,
                                size - 2 * BLOCK_MARGIN);
      if (left == 0)
        break;
      if (attempt == (NBLOCKS - 1) * BLOCK_PAGES)
        FAIL ("%zu pages still resident after %d frees", left, attempt);
      trigger = xmalloc (trigger_size);
      CHECK ((uintptr_t) trigger == expected);
      CHECK (usleep (10000) == 0);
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

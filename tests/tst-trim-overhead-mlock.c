/* A block that madvise could only partly release, because one of its
   pages was locked, is released once the page is unlocked, as
   tst-malloc-trim-overhead-mlock of the glibc branch.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <stdint.h>
#include <sys/mman.h>

#define BLOCK_PAGES 32
#define NBLOCKS 3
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

  size_t ps = getpagesize ();
  size_t size = BLOCK_PAGES * ps;
  size_t trigger_size = size + ps;
  char *blocks[NBLOCKS];
  void *guards[NBLOCKS];

  for (int i = 0; i < NBLOCKS; i++)
    {
      size_t bytes = i == NBLOCKS - 1 ? trigger_size : size;
      blocks[i] = xmalloc (bytes);
      memset (address_of (blocks[i]), 1, bytes);
      guards[i] = xmalloc (16);
    }

  /* Lock one page in the middle of the first block.  MADV_DONTNEED
     fails when it reaches that page.  */
  char *locked = address_of (blocks[0]);
  char *page = locked + (BLOCK_PAGES / 2) * ps;
  if (mlock (page, ps) != 0)
    UNSUPPORTED ("mlock: %s", strerror (errno));
  free (blocks[0]);

  /* Wait for longer than the longest trim delay; the locked page and
     the pages after it cannot be released.  */
  CHECK (sleep (3) == 0);
  free (blocks[1]);
  CHECK (resident_pages (locked + BLOCK_MARGIN, size - 2 * BLOCK_MARGIN) > 0);

  /* The scan may have stopped below the locked page.  It must return
     to the skipped range, even if that takes several frees.  Only
     reuse the larger trigger, never the block being checked.  */
  CHECK (munlock (page, ps) == 0);
  CHECK (sleep (2) == 0);
  void *trigger = blocks[NBLOCKS - 1];
  uintptr_t expected = (uintptr_t) address_of (trigger);
  for (int attempt = 1; ; ++attempt)
    {
      free (trigger);
      size_t left = resident_pages (locked + BLOCK_MARGIN,
                                    size - 2 * BLOCK_MARGIN);
      if (left == 0)
        break;
      if (attempt == NBLOCKS * BLOCK_PAGES)
        FAIL ("%zu pages still resident after %d frees", left, attempt);
      trigger = xmalloc (trigger_size);
      CHECK ((uintptr_t) trigger == expected);
      CHECK (usleep (10000) == 0);
    }

  for (int i = 0; i < NBLOCKS; i++)
    free (guards[i]);
  return 0;
}

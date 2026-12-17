/* Sampling a released block must preserve the aligned allocation's fill.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <stdint.h>
#include <sys/mman.h>

int
main (void)
{
  check_hymalloc ();
  CHECK (mallopt (M_MMAP_THRESHOLD, 32 << 20));
  CHECK (mallopt (M_TRIM_THRESHOLD, 256 << 20));
  CHECK (mallopt (M_PERTURB, 0xa5));

  /* Keep the free block below the top, and request enough pages to
     reach the sampling threshold even on systems with large pages.  */
  const size_t ps = getpagesize ();
  const size_t alignment = 512 << 10;
  const size_t size = 256 * ps;
  const size_t pool_size = size + (3 << 20);
  void *pool = xmalloc (pool_size);
  void *guard = xmalloc (64 << 10);
  uintptr_t start = (uintptr_t) address_of (pool);
  free (pool);
  CHECK (malloc_trim (0) == 1);

  /* Check a page inside the block and verify that posix_memalign
     actually reused it.  No intervening allocation may split it.  */
  uintptr_t page = (start + alignment + ps - 1) & -ps;
  unsigned char resident;
  CHECK (mincore ((void *) page, ps, &resident) == 0);
  CHECK ((resident & 1) == 0);

  void *p;
  CHECK (posix_memalign (&p, alignment, size) == 0);
  CHECK ((uintptr_t) p % alignment == 0);
  CHECK ((uintptr_t) p >= start && (uintptr_t) p + size <= start + pool_size);
  CHECK ((uintptr_t) p <= page && page + ps <= (uintptr_t) p + size);
  const volatile unsigned char *bytes = p;
  for (size_t i = 0; i < size; ++i)
    if (bytes[i] != 0x5a)
      FAIL ("byte %zu holds %#x, expected 0x5a", i, bytes[i]);

  free (p);
  free (guard);
  return 0;
}

/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   GLIBC_TUNABLES values mean the same as to glibc: blanks and a sign
   may come first, a leading 0 makes a number octal, and a negative
   value of an unsigned tunable wraps around.  */

#include "test.h"
#include <malloc.h>
#include <stdint.h>

int
main (int argc, char **argv)
{
  (void) argc;
  /* perturb=010 is 8, so that malloc fills new memory with 8 ^ 0xff.  */
  rerun_with_tunables (argv, "glibc.malloc.perturb= \t+010:"
		       "glibc.malloc.tcache_count=0:"
		       "glibc.malloc.trim_threshold=-1:"
		       "glibc.malloc.mmap_threshold=33554432");
  check_hymalloc ();

  unsigned char *p = xmalloc (64);
  if (*(volatile unsigned char *) p != (8 ^ 0xff))
    FAIL ("new memory holds %#x, expected %#x", p[0], 8 ^ 0xff);
  free (p);

  /* trim_threshold=-1 is SIZE_MAX: freeing a large block at the top of
     the heap does not shrink the heap.  */
  size_t before = mallinfo2 ().arena;
  char *big = xmalloc (8 << 20);
  char *small = xmalloc (16);
  free (small);
  free (big);
  if (mallinfo2 ().arena < before + (8 << 20))
    FAIL ("the heap shrank from %zu to %zu bytes", before + (8 << 20),
	  mallinfo2 ().arena);
  return 0;
}

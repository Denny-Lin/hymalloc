/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   GLIBC_TUNABLES values mean the same as to glibc: blanks and a sign
   may come first, and a leading 0 makes a number octal.  */

#include "test.h"

int
main (int argc, char **argv)
{
  (void) argc;
  /* perturb=010 is 8, so that malloc fills new memory with 8 ^ 0xff.  */
  rerun_with_tunables (argv, "glibc.malloc.perturb= \t+010:"
		       "glibc.malloc.tcache_count=0");
  check_hymalloc ();

  unsigned char *p = xmalloc (64);
  if (*(volatile unsigned char *) p != (8 ^ 0xff))
    FAIL ("new memory holds %#x, expected %#x", p[0], 8 ^ 0xff);
  free (p);
  return 0;
}

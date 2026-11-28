/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   A library for tst-fork-order.  Its constructor registers a fork
   handler, which a program normally does before its first call of
   malloc when it does it in a constructor, and the handler allocates
   memory, as glibc allows.  */

#include <pthread.h>
#include <stdlib.h>
#include <string.h>

static int prepared;

static void
prepare (void)
{
  /* Too large for the cache of the thread, so that malloc takes the
     lock of an arena.  */
  char *p = malloc (100000);
  if (p == NULL)
    abort ();
  memset (p, 1, 100000);
  free (p);
  prepared++;
}

static void __attribute__ ((constructor))
init (void)
{
  if (pthread_atfork (prepare, NULL, NULL) != 0)
    abort ();
}

int
fork_order_prepared (void)
{
  return prepared;
}

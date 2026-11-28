/* Many threads that allocate and free, also memory that other threads
   allocated, and the release of the cache of threads that exit.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <malloc.h>
#include <pthread.h>
#include <stdint.h>

#define THREADS 16
#define ITERATIONS 200000
#define SLOTS 4096

static void *slots[SLOTS];
static pthread_mutex_t slots_lock = PTHREAD_MUTEX_INITIALIZER;

static void *
worker (void *arg)
{
  uint64_t x = (uintptr_t) arg * 0x9e3779b97f4a7c15ull + 1;
  for (int i = 0; i < ITERATIONS; i++)
    {
      x ^= x << 13;
      x ^= x >> 7;
      x ^= x << 17;
      size_t n = (x & 0x3f) == 0 ? (x >> 8) % (1 << 20) : (x >> 8) % 512;
      unsigned char *p = malloc (n + 1);
      CHECK (p != NULL);
      p[0] = p[n] = (unsigned char) n;
      size_t s = (x >> 32) % SLOTS;
      pthread_mutex_lock (&slots_lock);
      unsigned char *old = slots[s];
      slots[s] = p;
      pthread_mutex_unlock (&slots_lock);
      free (old);
    }
  return NULL;
}

static void *
short_lived (void *arg)
{
  (void) arg;
  for (int i = 0; i < 64; i++)
    free (malloc (16 * (i + 1)));
  return NULL;
}

int
main (void)
{
  check_hymalloc ();

  pthread_t t[THREADS];
  for (uintptr_t i = 0; i < THREADS; i++)
    CHECK (pthread_create (&t[i], NULL, worker, (void *) i) == 0);
  for (int i = 0; i < THREADS; i++)
    CHECK (pthread_join (t[i], NULL) == 0);
  for (int i = 0; i < SLOTS; i++)
    free (slots[i]);

  /* Each thread that exits gives back its tcache, so that thousands of
     short threads do not leave memory in use behind them.  */
  size_t before = mallinfo2 ().uordblks;
  for (int i = 0; i < 2000; i++)
    {
      pthread_t s;
      CHECK (pthread_create (&s, NULL, short_lived, NULL) == 0);
      CHECK (pthread_join (s, NULL) == 0);
    }
  size_t after = mallinfo2 ().uordblks;
  if (after > before + (256 << 10))
    FAIL ("memory in use grew from %zu to %zu bytes", before, after);

  return 0;
}

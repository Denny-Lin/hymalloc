/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later
   Check live contents, zeroing, alignment, growth and cross-thread frees
   under each actual provider before accepting its measurements. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { THREADS = 4, SLOTS = 128, ROUNDS = 16 };
struct block { unsigned char *p; size_t size; unsigned char value; };
static struct block blocks[THREADS][SLOTS];
static pthread_barrier_t barrier;

static void
sync_threads (void)
{
  int error = pthread_barrier_wait (&barrier);
  if (error != 0 && error != PTHREAD_BARRIER_SERIAL_THREAD)
    abort ();
}

static void *
worker (void *arg)
{
  size_t id = (size_t) arg;
  for (int round = 0; round < ROUNDS; round++)
    {
      for (int i = 0; i < SLOTS; i++)
        {
          struct block *b = &blocks[id][i];
          b->size = 1 + (i * 97 + id * 53 + round * 31) % 8192;
          b->value = (unsigned char) (1 + (id + i + round) % 254);
          if (i % 4 == 0)
            {
              void *p = NULL;
              size_t alignment = i % 8 == 0 ? 4096 : 64;
              if (posix_memalign (&p, alignment, b->size) != 0
                  || (uintptr_t) p % alignment != 0)
                abort ();
              b->p = p;
            }
          else if (i % 4 == 1)
            {
              b->p = calloc (b->size, 1);
              if (b->p == NULL)
                abort ();
              for (size_t j = 0; j < b->size; j++)
                if (b->p[j] != 0)
                  abort ();
            }
          else
            b->p = malloc (b->size);
          if (b->p == NULL)
            abort ();
          memset (b->p, b->value, b->size);
        }
      sync_threads ();
      /* Each worker owns exactly one other worker's complete row here. */
      size_t owner = (id + 1) % THREADS;
      for (int i = 0; i < SLOTS; i++)
        {
          struct block *b = &blocks[owner][i];
          size_t expanded = b->size + 16384;
          unsigned char *p = realloc (b->p, expanded);
          if (p == NULL)
            abort ();
          for (size_t j = 0; j < b->size; j++)
            if (p[j] != b->value)
              abort ();
          memset (p, b->value, expanded);
          for (size_t j = 0; j < expanded; j++)
            if (p[j] != b->value)
              abort ();
          free (p);
          b->p = NULL;
        }
      sync_threads ();
    }
  return NULL;
}

int
main (void)
{
  pthread_t threads[THREADS];
  if (pthread_barrier_init (&barrier, NULL, THREADS) != 0)
    return 1;
  for (size_t i = 0; i < THREADS; i++)
    if (pthread_create (&threads[i], NULL, worker, (void *) i) != 0)
      return 1;
  for (int i = 0; i < THREADS; i++)
    if (pthread_join (threads[i], NULL) != 0)
      return 1;
  pthread_barrier_destroy (&barrier);
  puts ("allocator stress passed");
  return 0;
}

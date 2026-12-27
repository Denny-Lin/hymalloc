/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   quiet THREADS RATE SECONDS: how soon does memory go back if a busy program
   becomes quiet?  Each thread allocates 64 MiB of blocks of 16 to 2000 bytes,
   replaces random ones for a second and frees all.  Then all but one wait, and
   that one allocates and frees 300 blocks of 48 bytes RATE times per second.
   Prints the resident memory in MiB at the peak, when it becomes quiet and at
   the end, and after how many seconds a half and three quarters of what was
   resident when it became quiet were gone, or -1.  */

#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

enum { BYTES = 64 << 20, MOST = 2000, COUNT = BYTES / (MOST / 2) };
static pthread_barrier_t barrier;

static double
now (void)
{
  struct timespec t;
  clock_gettime (CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec / 1e9;
}

static double
resident (void)
{
  long pages = 0;
  FILE *f = fopen ("/proc/self/statm", "r");
  if (f == NULL || fscanf (f, "%*s %ld", &pages) != 1)
    abort ();
  fclose (f);
  return (double) pages * sysconf (_SC_PAGESIZE) / (1 << 20);
}

static void *
get (uint64_t *x)
{
  *x ^= *x << 13;
  *x ^= *x >> 7;
  *x ^= *x << 17;
  size_t n = 16 + (*x >> 20) % (MOST - 16);
  void *p = malloc (n);
  if (p == NULL)
    abort ();
  return memset (p, 1, n);
}

static void *
work (void *arg)
{
  uint64_t x = 88172645463325252UL + (uintptr_t) arg * 7919;
  void **p = calloc (COUNT, sizeof *p);
  if (p == NULL)
    abort ();
  for (int i = 0; i < COUNT; i++)
    p[i] = get (&x);
  for (double end = now () + 1; now () < end;)
    for (int i = 0; i < 1000; i++)
      {
	int k = (x >> 11) % COUNT;
	free (p[k]);
	p[k] = get (&x);
      }
  pthread_barrier_wait (&barrier);	/* The peak.  */
  pthread_barrier_wait (&barrier);
  for (int i = 0; i < COUNT; i++)
    free (p[i]);
  free (p);
  pthread_barrier_wait (&barrier);
  if (arg != NULL)
    pthread_barrier_wait (&barrier);	/* Until the end.  */
  return NULL;
}

int
main (int argc, char **argv)
{
  if (argc != 4)
    return 2;
  int threads = atoi (argv[1]), rate = atoi (argv[2]), seconds = atoi (argv[3]);
  if (threads < 2 || threads > 64 || rate < 1 || seconds < 1)
    return 2;
  pthread_t t[64];
  pthread_barrier_init (&barrier, NULL, threads + 1);
  for (int i = 1; i <= threads; i++)
    if (pthread_create (&t[i - 1], NULL, work, (void *) (uintptr_t) i) != 0)
      return 1;
  pthread_barrier_wait (&barrier);
  double peak = resident ();
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  double first = resident (), half = -1, most = -1, begin = now (), last = 0;
  struct timespec pause = { 1 / rate, 1000000000L / rate % 1000000000L };
  while (now () - begin < seconds)
    {
      void *p[300];
      for (int i = 0; i < 300; i++)
	if ((p[i] = malloc (48)) == NULL)
	  return 1;
      for (int i = 0; i < 300; i++)
	free (p[i]);
      double at = now () - begin;
      if (at - last >= 0.02)
	{
	  last = at;
	  double r = resident ();
	  if (half < 0 && r <= first / 2)
	    half = at;
	  if (most < 0 && r <= first / 4)
	    most = at;
	}
      nanosleep (&pause, NULL);
    }
  printf ("%.0f %.0f %.0f %.2f %.2f\n", peak, first, resident (), half, most);
  pthread_barrier_wait (&barrier);
  for (int i = 0; i < threads; i++)
    pthread_join (t[i], NULL);
  return 0;
}

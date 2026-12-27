/* A program that has used much memory in blocks of up to 64 KiB and then uses
   little gives most of it back, although it frees no large chunk any more.
   The clock is 100 times as fast.  The release then seems to take 100 times as
   long, so the test sets a budget that is that much larger.  How long memory
   stays depends on what it costs to get it, so the test waits longer if it took
   longer to use it.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/syscall.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>

/* Only the clock is that fast, and not what malloc can do until it goes on.  So
   SECONDS are more than needed.  */
enum { SPEED = 100, COUNT = 400000, SECONDS = 1000 };

int
clock_gettime (clockid_t id, struct timespec *ts)
{
  static int64_t start;			/* For both, which are compared.  */
  int result = syscall (SYS_clock_gettime, id, ts);
  if (result == 0 && (id == CLOCK_MONOTONIC || id == CLOCK_MONOTONIC_COARSE))
    {
      int64_t t = ts->tv_sec * INT64_C (1000000000) + ts->tv_nsec;
      if (start == 0)
	start = t;
      t = start + (t - start) * SPEED;
      ts->tv_sec = t / 1000000000;
      ts->tv_nsec = t % 1000000000;
    }
  return result;
}

static double
now (void)
{
  struct timespec t;
  CHECK (clock_gettime (CLOCK_MONOTONIC, &t) == 0);
  return t.tv_sec + t.tv_nsec * 1e-9;
}

static size_t
resident (void)
{
  size_t pages = 0;
  FILE *f = fopen ("/proc/self/statm", "r");
  CHECK (f != NULL && fscanf (f, "%*u %zu", &pages) == 1);
  fclose (f);
  return pages * getpagesize ();
}

static char *p[COUNT];

static void
use (int count)
{
  for (int i = 0; i < count; i++)
    *(p[i] = xmalloc (100)) = 1;
  for (int i = 0; i < count; i++)
    free (p[i]);
}

/* Allocate and free COUNT blocks at a time until most of the FULL bytes that
   were resident are not any more.  It took TIME to use them.  */
static void
use_little (int count, size_t full, double time)
{
  double end = now () + SECONDS + 10 * time;
  size_t after;
  do
    {
      use (count);
      usleep (50);
      after = resident ();
    }
  while (after > full / 4 && now () < end);
  if (after > full / 4)
    FAIL ("%d blocks: %zu bytes are resident at the peak and %zu after",
	  count, full, after);
}

/* After the peak, allocate and free COUNT blocks at a time.  With LARGE, the
   peak is in chunks of malloc.c, which are one free chunk after that.  Small
   chunks then fill the holes between slabs and are cut from its start, so that
   it is in none of the trees whose memory is released.  The blocks have their
   slabs before, since a new slab would put it back there.  */
static void
run (int count, bool large)
{
  int n = large ? 1000 : COUNT;
  double time = now ();
  for (int i = 0; i < n; i++)
    {
      size_t size = large ? 100000 : 64 + i % 449;
      memset (p[i] = xmalloc (size), 1, size);
    }
  /* It keeps the free chunk from becoming a part of the top chunk.  */
  CHECK (malloc (100000) != NULL);
  size_t full = resident ();
  time = now () - time;
  for (int i = 0; i < n; i++)
    free (p[i]);
  use (count);
  for (int i = 0; large && i < 10000; i++)
    CHECK (malloc (0) != NULL);
  use_little (count, full, time);
}

/* The same if threads have used the memory and ended.  Nobody else frees in
   their arenas.  They come twice, since an arena can keep its memory for the
   next thread if one follows another.  */
enum { THREADS = 4, EACH = 30000, SIZE = 1000 };
static pthread_barrier_t barrier;

static void *
peak (void *arg)
{
  char **q = arg;
  for (int i = 0; i < EACH; i++)
    memset (q[i] = xmalloc (SIZE), 1, SIZE);
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  for (int i = 0; i < EACH; i++)
    free (q[i]);
  return NULL;
}

static void
run_threads (void)
{
  size_t full = 0;
  double time = 0;
  CHECK (pthread_barrier_init (&barrier, NULL, THREADS + 1) == 0);
  for (int round = 0; round < 2; round++)
    {
      pthread_t t[THREADS];
      double start = now ();
      for (int i = 0; i < THREADS; i++)
	CHECK (pthread_create (&t[i], NULL, peak, p + i * EACH) == 0);
      pthread_barrier_wait (&barrier);
      full = resident ();
      time += now () - start;
      pthread_barrier_wait (&barrier);
      for (int i = 0; i < THREADS; i++)
	CHECK (pthread_join (t[i], NULL) == 0);
    }
  use_little (2000, full, time);
}

int
main (int argc, char **argv)
{
  static const struct { int count; bool large; } loads[]
    = { { 2000, false }, { 200, false }, { 200, true } };
  check_hymalloc ();
  /* The system can make a huge page from a few used pages and released ones around
     them, which brings the memory back.  That is not tested here.  */
  CHECK (prctl (PR_SET_THP_DISABLE, 1, 0, 0, 0) == 0);
  if (no_slabs ())
    UNSUPPORTED ("small blocks do not come from slabs");
  if (argc == 1)
    {
      CHECK (setenv ("GLIBC_TUNABLES", "glibc.malloc.trim_overhead=1000", 1)
	     == 0);
      execl ("/proc/self/exe", argv[0], "again", NULL);
      FAIL ("cannot run the test again");
    }
  for (int i = 0; i < 4; i++)
    {
      pid_t pid = fork ();
      CHECK (pid >= 0);
      if (pid == 0)
	{
	  alarm (600);
	  if (i == 3)
	    run_threads ();
	  else
	    run (loads[i].count, loads[i].large);
	  _exit (0);
	}
      int status;
      CHECK (waitpid (pid, &status, 0) == pid && status == 0);
    }
  return 0;
}

/* More checks for the release of idle memory.  As in tst-small-idle.c, the
   clock is 100 times as fast.  tst-small-idle-more runs all, tst-small-idle-more NAME only
   one.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>

enum { SPEED = 100, SECONDS = 1000, LARGE = 100000 };

int
clock_gettime (clockid_t id, struct timespec *ts)
{
  static int64_t start;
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

/* So many calls that release memory take long, as if another thread had the CPU
   in the meantime.  */
static volatile int stalls;

/* Or all of them wait for a lock of the system.  EARLY counts those that come
   sooner after the last one than that has taken.  */
static volatile bool waits;
static volatile int releases, early;
static double now (void);

int
madvise (void *a, size_t n, int advice)
{
  static double last_start, last_end;
  if (advice == MADV_DONTNEED && stalls > 0)
    {
      stalls--;
      usleep (95000);
    }
  if (advice == MADV_DONTNEED && waits)
    {
      double start = now ();
      releases++;
      early += start - last_end < 0.9 * (last_end - last_start);
      usleep (5000);
      last_start = start;
      last_end = now ();
    }
  return syscall (SYS_madvise, a, n, advice);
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

/* Allocate and free COUNT blocks of SIZE bytes at a time until most of the FULL
   bytes that were resident are not any more.  It took TIME to use them.  */
static void
use_little (int count, size_t size, size_t full, double time)
{
  double end = now () + SECONDS + 10 * time;
  char *p[count];
  size_t after;
  do
    {
      for (int i = 0; i < count; i++)
	*(p[i] = xmalloc (size)) = 1;
      for (int i = 0; i < count; i++)
	free (p[i]);
      usleep (50);
      after = resident ();
    }
  while (after > full / 4 && now () < end);
  if (after > full / 4)
    FAIL ("%zu bytes are resident at the peak and %zu after", full, after);
}

/* A thread that does not end, and frees no large chunk.  */
static void *
in_thread (void *arg)
{
  enum { N = 400000 };
  static char *p[N];
  double time = now ();
  for (int i = 0; i < N; i++)
    memset (p[i] = xmalloc (64 + i % 449), 1, 64 + i % 449);
  size_t full = resident ();
  time = now () - time;
  for (int i = 0; i < N; i++)
    free (p[i]);
  use_little (2000, 100, full, time);
  return arg;
}

static void
test_thread (void)
{
  pthread_t t;
  CHECK (pthread_create (&t, NULL, in_thread, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
}

/* A small chunk was cut from a large free one, which is in no tree since then.
   What is known about its pages must not get lost when a slab is taken from
   another chunk that is hardly larger than it.  */
static void
test_outside (void)
{
  enum { N = 1000, HOLES = 64 };
  static char *hole[HOLES], *p[N];
  double time = now ();
  for (int i = 0; i < HOLES; i++)
    {
      hole[i] = xmalloc (LARGE);
      CHECK (xmalloc (20000 + i * 16) != NULL);
    }
  for (int i = 0; i < N; i++)
    memset (p[i] = xmalloc (LARGE), 1, LARGE);
  CHECK (xmalloc (LARGE) != NULL);
  size_t full = resident ();
  time = now () - time;
  for (int i = 0; i < N; i++)
    free (p[i]);
  /* These are not from slabs.  They fill small holes first.  */
  for (int i = 0; i < 10000; i++)
    CHECK (malloc (0) != NULL);
  int count = 0;
  for (int i = 0; i < HOLES; i++)
    if (-((uintptr_t) hole[i] - 16) % 65536 + 65536 + 64 < LARGE)
      {
	free (hole[i]);
	count++;
      }
  CHECK (count > 0);
  /* The first block of this size, and then nothing larger is freed.  */
  use_little (200, 100, full, time);
}

/* Threads have ended, and another one looks at their arenas all the time, which
   locks them.  Then this one cannot always release their memory, but it tries
   again.  */
enum { PEAKS = 4, EACH = 30000 };
static pthread_barrier_t barrier;
static volatile bool stop;

static void *
peak (void *arg)
{
  char **p = arg;
  for (int i = 0; i < EACH; i++)
    memset (p[i] = xmalloc (1000), 1, 1000);
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  for (int i = 0; i < EACH; i++)
    free (p[i]);
  return NULL;
}

static void *
look (void *arg)
{
  while (!stop)
    CHECK (mallinfo2 ().arena > 0);
  return arg;
}

static void
test_locked (void)
{
  static char *p[PEAKS * EACH];
  size_t full = 0;
  double time = 0;
  pthread_t t[PEAKS], u;
  CHECK (pthread_barrier_init (&barrier, NULL, PEAKS + 1) == 0);
  /* Twice, since an arena keeps its memory if one thread follows another.  */
  for (int round = 0; round < 2; round++)
    {
      double start = now ();
      for (int i = 0; i < PEAKS; i++)
	CHECK (pthread_create (&t[i], NULL, peak, p + i * EACH) == 0);
      pthread_barrier_wait (&barrier);
      full = resident ();
      time += now () - start;
      pthread_barrier_wait (&barrier);
      for (int i = 0; i < PEAKS; i++)
	CHECK (pthread_join (t[i], NULL) == 0);
    }
  CHECK (pthread_create (&u, NULL, look, NULL) == 0);
  use_little (2000, 100, full, time);
  stop = true;
  CHECK (pthread_join (u, NULL) == 0);
}

/* Threads have ended twice in a short time, and then the program only uses
   blocks that are too large for slabs.  */
static void
test_large (void)
{
  static char *p[PEAKS * EACH];
  size_t full = 0;
  double time = 0;
  pthread_t t[PEAKS];
  CHECK (pthread_barrier_init (&barrier, NULL, PEAKS + 1) == 0);
  for (int round = 0; round < 2; round++)
    {
      double start = now ();
      for (int i = 0; i < PEAKS; i++)
	CHECK (pthread_create (&t[i], NULL, peak, p + i * EACH) == 0);
      pthread_barrier_wait (&barrier);
      full = resident ();
      time += now () - start;
      pthread_barrier_wait (&barrier);
      for (int i = 0; i < PEAKS; i++)
	CHECK (pthread_join (t[i], NULL) == 0);
    }
  use_little (100, 20000, full, time);
}

/* A thread waits, and another one has freed all its blocks and goes on with a
   few of them.  They are not in the arena of the one that frees.  */
static void *
allocate_and_wait (void *arg)
{
  char **p = arg;
  for (int i = 0; i < PEAKS * EACH; i++)
    memset (p[i] = xmalloc (1000), 1, 1000);
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  return NULL;
}

static void
test_waiting (void)
{
  static char *p[PEAKS * EACH];
  pthread_t t;
  double time = now ();
  CHECK (pthread_barrier_init (&barrier, NULL, 2) == 0);
  CHECK (pthread_create (&t, NULL, allocate_and_wait, p) == 0);
  pthread_barrier_wait (&barrier);
  size_t full = resident ();
  time = now () - time;
  for (int i = 0; i < PEAKS * EACH; i++)
    free (p[i]);
  use_little (2000, 1000, full, time);
  pthread_barrier_wait (&barrier);
  CHECK (pthread_join (t, NULL) == 0);
}

/* Two of the first three measurements of what a release costs are far too long,
   because the thread did not run.  */
static void
test_stalled (void)
{
  static char *p[PEAKS * EACH];
  double time = now ();
  stalls = 2;
  for (int i = 0; i < PEAKS * EACH; i++)
    memset (p[i] = xmalloc (1000), 1, 1000);
  size_t full = resident ();
  time = now () - time;
  for (int i = 0; i < PEAKS * EACH; i++)
    free (p[i]);
  use_little (2000, 100, full, time);
  CHECK (stalls == 0);
}

/* Allocate and free more blocks than a thread keeps, for so many SECONDS.  */
static void
little_for (double seconds)
{
  char *p[200];
  for (double end = now () + seconds; now () < end; usleep (50))
    {
      for (int i = 0; i < 200; i++)
	p[i] = xmalloc (100);
      for (int i = 0; i < 200; i++)
	free (p[i]);
    }
}

/* The time that they wait counts for the budget.  */
static void
test_blocked (void)
{
  static char *p[PEAKS * EACH];
  double time = now ();
  for (int i = 0; i < PEAKS * EACH; i++)
    memset (p[i] = xmalloc (1000), 1, 1000);
  size_t full = resident ();
  time = now () - time;
  waits = true;
  for (int i = 0; i < PEAKS * EACH; i++)
    free (p[i]);
  use_little (2000, 100, full, time);
  if (early > releases / 4)
    FAIL ("%d of %d releases are too early", early, releases);
}

/* The program writes 8 bytes past a block, over the size of the free chunk
   after it.  That must not clear a block in use.  */
static void
test_damaged_size (void)
{
  enum { HOLE = (7 << 20) + 300000, SIZE = 3 << 20 };
  CHECK (mallopt (M_MMAP_THRESHOLD, 32 << 20) == 1);
  /* The slab that is used later.  */
  little_for (1);
  char *before = address_of (xmalloc (LARGE)), *hole = xmalloc (HOLE);
  char *after = xmalloc (SIZE);
  CHECK (xmalloc (LARGE) != NULL);
  memset (hole, 1, HOLE);
  memset (after, 1, SIZE);
  free (hole);
  pid_t pid = fork ();
  CHECK (pid >= 0);
  if (pid == 0)
    {
      memcpy (before + malloc_usable_size (before), "AAAAAAAA", 8);
      for (int i = 0; i < 40; i++)
	{
	  little_for (10);
	  if (memchr (after, 0, SIZE) != NULL)
	    _exit (1);
	}
      _exit (2);
    }
  int status;
  CHECK (waitpid (pid, &status, 0) == pid);
  if (!WIFSIGNALED (status))
    FAIL ("a block in use was cleared, or nothing found: %#x", status);
}

/* As if the kernel had a huge page for the last byte of the SIZE at P.  */
enum { HUGE = 2 << 20 };
static void
fill_huge_page (char *p, size_t size)
{
  size_t ps = getpagesize ();
  uintptr_t end = (uintptr_t) p + size;
  for (uintptr_t page = (end + ps - 1) & -ps; page < ((end + HUGE - 1) & -HUGE);
       page += ps)
    {
      volatile char *c = (char *) page;
      *c = *c;
    }
}

/* The last thread of an arena ends, and the next one has used the start of the
   free chunks, with such pages.  */
enum { HOLES = 11, HOLE = 4700 << 10, HOLE_USED = 2560 << 10 };

static void *
use_holes (void *arg)
{
  static char *guard[HOLES];
  char *p[HOLES];
  size_t size = guard[0] == NULL ? HOLE : HOLE_USED;
  for (int i = 0; i < HOLES; i++)
    {
      memset (p[i] = xmalloc (size), 1, size);
      if (size != HOLE)
	fill_huge_page (p[i], size);
      else
	guard[i] = xmalloc (LARGE);
    }
  for (int i = 0; i < HOLES; i++)
    free (p[i]);
  return arg;
}

static void
test_end_huge_page (void)
{
  pthread_t t;
  CHECK (mallopt (M_MMAP_THRESHOLD, 32 << 20) == 1);
  little_for (1);
  size_t before = resident (), after;
  for (int i = 0; i < 2; i++)
    {
      CHECK (pthread_create (&t, NULL, use_holes, NULL) == 0);
      CHECK (pthread_join (t, NULL) == 0);
      little_for (100);
    }
  double end = now () + SECONDS;
  do
    {
      little_for (1);
      after = resident ();
    }
  while (after > before + HOLES * HUGE / 8 && now () < end);
  if (after > before + HOLES * HUGE / 8)
    FAIL ("%zu bytes are resident before and %zu after", before, after);
}

/* Blocks at the start of released chunks bring back a huge page each that
   reaches past their end, and are freed again.  */
static void
test_huge_page (void)
{
  enum { N = 40, HOLE = 4700 << 10, SIZE = 2560 << 10 };
  static char *p[N];
  double time = now ();
  CHECK (mallopt (M_MMAP_THRESHOLD, 32 << 20) == 1);
  for (int i = 0; i < N; i++)
    {
      memset (p[i] = xmalloc (HOLE), 1, HOLE);
      CHECK (xmalloc (LARGE) != NULL);
    }
  size_t full = resident ();
  time = now () - time;
  for (int i = 0; i < N; i++)
    free (p[i]);
  use_little (200, 100, full, time);
  /* Until nothing is left to release.  */
  little_for (400 + 10 * time);
  size_t before = resident ();
  for (int i = 0; i < N; i++)
    {
      memset (p[i] = xmalloc (SIZE), 1, SIZE);
      fill_huge_page (p[i], SIZE);
    }
  for (int i = 0; i < N; i++)
    free (p[i]);
  size_t after;
  double end = now () + SECONDS + 10 * time;
  do
    {
      little_for (1);
      after = resident ();
    }
  while (after > before + N * HUGE / 8 && now () < end);
  if (after > before + N * HUGE / 8)
    FAIL ("%zu bytes are resident before and %zu after", before, after);
}

#define T(name) { #name, test_##name }
static const struct { const char *name; void (*test) (void); } tests[]
  = { T (thread), T (outside), T (locked), T (large),
      T (waiting), T (stalled), T (huge_page), T (blocked),
      T (damaged_size), T (end_huge_page) };
enum { TESTS = sizeof tests / sizeof tests[0] };

int
main (int argc, char **argv)
{
  int failed = 0;
  check_hymalloc ();
  /* The system can make a huge page from a few used pages and released ones around
     them, which brings the memory back.  That is not tested here.  */
  CHECK (prctl (PR_SET_THP_DISABLE, 1, 0, 0, 0) == 0);
  if (no_slabs ())
    UNSUPPORTED ("small blocks do not come from slabs");
  for (int i = 0; i < TESTS; i++)
    if (argc == 2 && strcmp (argv[1], tests[i].name) == 0)
      {
	if (getenv ("HYMALLOC_TEST_RERUN") == NULL)
	  rerun_with_tunables (argv, "glibc.malloc.trim_overhead=1000");
	alarm (300);
	tests[i].test ();
	return 0;
      }
  CHECK (argc == 1);
  for (int i = 0; i < TESTS; i++)
    {
      int status;
      pid_t pid = fork ();
      CHECK (pid >= 0);
      if (pid == 0)
	{
	  execl ("/proc/self/exe", argv[0], tests[i].name, NULL);
	  _exit (1);
	}
      CHECK (waitpid (pid, &status, 0) == pid);
      if (status != 0)
	{
	  printf ("%s: status %#x\n", tests[i].name, status);
	  failed++;
	}
    }
  return failed > 0;
}

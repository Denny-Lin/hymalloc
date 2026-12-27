/* How many full packs a bin keeps is learned.  The test sets the clock, so that
   each step is the same on all machines.  Whether a block was in a pack can be
   seen from its address: those from slabs come in the order of their addresses,
   and those from packs in the order in which they were freed.
   tst-small-learn runs all, tst-small-learn NAME only one.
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

/* As in small.c: a pack has 126 blocks of up to 512 bytes, and a thread has 2.
   RETURN blocks go back to their slabs at once.  */
enum { SIZE = 256, TICK = 48, PACK = 126, OWN = 2 * PACK, RETURN = 24,
       N = 40 * PACK };

static volatile int64_t clock_ms = 1000000;
static __thread int64_t late;
static volatile int cost;		/* Each look at the precise clock takes
					   so many ms.  */
static volatile int cost_ns;		/* And so many ns, which only it sees.  */
static volatile int64_t spent_ns;
static volatile int precise;		/* How many of them there were.  */
static volatile int coarse;		/* The same for the other clock.  */

int
clock_gettime (clockid_t id, struct timespec *t)
{
  int result = syscall (SYS_clock_gettime, id, t);
  if (id == CLOCK_MONOTONIC)
    {
      clock_ms += cost;
      spent_ns += cost_ns;
      precise++;
    }
  else if (id == CLOCK_MONOTONIC_COARSE)
    coarse++;
  if (id == CLOCK_MONOTONIC || id == CLOCK_MONOTONIC_COARSE)
    {
      int64_t ns = (clock_ms - late) * 1000000;
      if (id == CLOCK_MONOTONIC)
	ns += spent_ns;
      *t = (struct timespec) { ns / 1000000000, ns % 1000000000 };
    }
  return result;
}

/* As in small.c.  */
enum { META = 512 << 10 };
static int metas;

void *
mmap (void *a, size_t n, int prot, int flags, int fd, off_t offset)
{
  metas += n == META;
  return (void *) syscall (SYS_mmap, a, n, prot, flags, fd, offset);
}

/* With this, all threads share one part.  */
static bool one_part;

int
get_nprocs (void)
{
  return one_part ? 1 : sysconf (_SC_NPROCESSORS_ONLN);
}

/* Exchange the two packs of the thread TIMES times, for which it needs no bin.
   Once after the clock has gone on, free looks for something to do, one of three
   things in turn, but maybe only at the 257th exchange.  If it has found nothing,
   it rests for up to 58 ms, but not if the last look was REST ms ago.  */
enum { REST = 120 };
static void
exchange (int times)
{
  void *p[PACK + 2];
  for (int i = 0; i < times; i++)
    {
      for (int j = 0; j < PACK + 2; j++)
	p[j] = xmalloc (TICK);
      for (int j = 0; j < PACK + 2; j++)
	free (p[j]);
    }
}

/* MS later, look COUNT times at bins with full packs.  */
static void
look (int ms, int count)
{
  clock_ms += ms;
  for (int i = 0; i < 3 * count; i++)
    {
      clock_ms += i % 3 == 0 ? REST : 1;
      exchange (300);
    }
}

/* After a look, go on until all packs that can go are gone, in less than 2 s.  */
static void
go_on (void)
{
  exchange (300);
  for (int i = 0; i < 1500; i++)
    {
      clock_ms++;
      exchange (2);
    }
}

static unsigned int
random_below (unsigned int n)
{
  static unsigned int r = 1;
  r = r * 1103515245 + 12345;
  return (r >> 8) % n;
}

static void *p[8 * N];

static void
allocate (int n)
{
  for (int i = 0; i < n; i++)
    p[i] = xmalloc (SIZE);
}

static void
free_shuffled (int n)
{
  for (int i = n - 1; i > 0; i--)
    {
      int j = random_below (i + 1);
      void *t = p[i];
      p[i] = p[j];
      p[j] = t;
    }
  for (int i = 0; i < n; i++)
    free (p[i]);
}

/* How many of the next COUNT blocks come from packs, in another process, which
   does not change this one.  */
static int
from_packs (int count)
{
  int status, fd[2], n = 0;
  CHECK (pipe (fd) == 0);
  pid_t pid = fork ();
  CHECK (pid >= 0);
  if (pid == 0)
    {
      allocate (count);
      for (int i = 1; i < count; i++)
	n += (char *) p[i] != (char *) p[i - 1] + SIZE;
      CHECK (write (fd[1], &n, sizeof n) == sizeof n);
      _exit (0);
    }
  CHECK (read (fd[0], &n, sizeof n) == sizeof n);
  CHECK (waitpid (pid, &status, 0) == pid && status == 0);
  close (fd[0]);
  close (fd[1]);
  return n;
}

#define CHECK_PACKS(count, lo, hi)					      \
  do {									      \
    int n_ = from_packs (count);					      \
    if (n_ < (lo) || n_ > (hi))						      \
      FAIL ("%d blocks come from packs, not %d to %d", n_, (int) (lo),	      \
	    (int) (hi));						      \
  } while (0)

/* Now the bin keeps N blocks.  */
static void
learn (void)
{
  for (int i = 0; i < 3; i++)
    {
      allocate (N);
      free_shuffled (N);
    }
}

/* At first, all but the packs of the thread go back to their slabs, then as
   many are kept as were needed again, and not more.  */
static void
test_keep (void)
{
  allocate (N);
  free_shuffled (N);
  CHECK_PACKS (N, OWN / 2, OWN * 3);
  learn ();
  CHECK_PACKS (N, N * 8 / 10, N);
  allocate (8 * N);
  free_shuffled (8 * N);
  CHECK_PACKS (8 * N, N * 8 / 10, 2 * N);
}

/* What malloc_trim puts back was not a mistake.  */
static void
test_trim (void)
{
  learn ();
  allocate (N);
  free_shuffled (N);
  for (int i = 0; i < 4; i++)
    {
      malloc_trim (0);
      allocate (N);
      free_shuffled (N);
    }
  allocate (8 * N);
  free_shuffled (8 * N);
  CHECK_PACKS (8 * N, N * 8 / 10, 2 * N);
}

/* Packs that are not needed go, first at once, and if that was a mistake only
   after twice that time, but at most after a minute.  */
static void
test_wait (void)
{
  exchange (10);
  learn ();
  look (100, 1);
  CHECK_PACKS (N, N * 8 / 10, N);
  /* All packs were needed since, so that none goes.  */
  for (int i = 0; i < 20; i++)
    {
      allocate (N);
      free_shuffled (N);
      look (100, 1);
    }
  CHECK_PACKS (N, N * 8 / 10, N);
  /* 10 s later they go.  */
  look (10000, 1);
  go_on ();
  CHECK_PACKS (N, 0, OWN * 3);
  /* This was a mistake, which is seen when they are needed once.  */
  allocate (N);
  free_shuffled (N);
  CHECK_PACKS (N, N * 8 / 10, N);
  look (30000, 1);
  look (15000, 1);
  go_on ();
  CHECK_PACKS (N, N * 8 / 10, N);
  look (10000, 1);
  go_on ();
  CHECK_PACKS (N, 0, OWN * 3);
  /* That was after 26 s.  After 55 s, it does not become 110.  */
  learn ();
  look (100000, 1);
  look (55000, 1);
  go_on ();
  CHECK_PACKS (N, 0, OWN * 3);
  learn ();
  look (100000, 1);
  look (55000, 1);
  go_on ();
  CHECK_PACKS (N, N * 8 / 10, N);
  look (10000, 1);
  go_on ();
  CHECK_PACKS (N, 0, OWN * 3);
  /* The bin does not keep them any more: what it keeps now is not more than
     before.  */
  learn ();
  allocate (8 * N);
  free_shuffled (8 * N);
  CHECK_PACKS (8 * N, N * 8 / 10, 2 * N);
}

/* If only some of the packs were needed, the others go.  */
static void
test_half (void)
{
  exchange (10);
  learn ();
  look (100, 1);
  look (20000, 1);
  go_on ();
  learn ();
  /* Now it watches them for 40 s.  */
  look (50000, 1);
  allocate (N / 2);
  free_shuffled (N / 2);
  look (45000, 1);
  go_on ();
  /* A block from a slab counts too if one of its neighbors is in a pack.  */
  CHECK_PACKS (N, N * 3 / 10, N * 85 / 100);
}

/* The packs of one size are always needed, and those of a larger one are not.  */
static void
test_other_size (void)
{
  static void *q[N];
  exchange (10);
  for (int round = 0; round < 3; round++)
    {
      for (int i = 0; i < N; i++)
	q[i] = xmalloc (2 * SIZE);
      for (int i = 0; i < N; i++)
	free (q[i]);
    }
  learn ();
  size_t before = mallinfo2 ().ordblks;
  for (int i = 0; i < 1000; i++)
    {
      allocate (N);
      free_shuffled (N);
      look (100, 1);
    }
  size_t after = mallinfo2 ().ordblks;
  if (after + N / 4 > before)
    FAIL ("%zu free blocks before and %zu after", before, after);
}

/* What this takes is limited: if each look takes 1 ms, there is one in 100 ms.  */
static void
test_budget (void)
{
  const char *budget = getenv ("GLIBC_TUNABLES");
  if (budget != NULL && strstr (budget, "trim_overhead=1000") != NULL)
    UNSUPPORTED ("there is no limit");
  exchange (10);
  learn ();
  cost = 1;
  go_on ();
  cost = 0;
  CHECK_PACKS (N, N / 2, N);
}

/* How many of the next COUNT blocks of each size come from packs.  All sizes
   that there are from 144 to 1024.  */
enum { SIZES = 24 };
#define SIZE_OF(s) ((size_t) (9 + (s) % 8) << (4 + (s) / 8))
static int
sizes_from_packs (int count)
{
  int status, fd[2], n = 0;
  CHECK (pipe (fd) == 0);
  pid_t pid = fork ();
  CHECK (pid >= 0);
  if (pid == 0)
    {
      for (int s = 0; s < SIZES; s++)
	for (int i = 0; i < count; i++)
	  {
	    p[i] = xmalloc (SIZE_OF (s));
	    n += i > 0 && (char *) p[i] != (char *) p[i - 1] + SIZE_OF (s);
	  }
      CHECK (write (fd[1], &n, sizeof n) == sizeof n);
      _exit (0);
    }
  CHECK (read (fd[0], &n, sizeof n) == sizeof n);
  CHECK (waitpid (pid, &status, 0) == pid && status == 0);
  close (fd[0]);
  close (fd[1]);
  return n;
}

/* Also a thread that rests soon sees that the packs of many sizes are idle, not
   only those of one with each look.  */
static void
test_sizes (void)
{
  enum { COUNT = 20 * PACK, STEPS = 3000 };
  /* If to release memory took no time, the arena would measure again each time
     how long it takes, and the thread would not rest.  */
  cost_ns = 100;
  exchange (10);
  /* The packs of the thread have their turn first.  */
  look (100, 30);
  for (int i = 0; i < STEPS; i++)
    {
      clock_ms++;
      exchange (4);
    }
  for (int s = 0; s < SIZES; s++)
    for (int round = 0; round < 3; round++)
      {
	for (int i = 0; i < COUNT; i++)
	  p[i] = xmalloc (SIZE_OF (s));
	free_shuffled (COUNT);
      }
  int before = sizes_from_packs (COUNT);
  for (int i = 0; i < STEPS; i++)
    {
      clock_ms++;
      exchange (4);
    }
  int after = sizes_from_packs (COUNT);
  if (before < SIZES * COUNT / 2 || after > before / 2)
    FAIL ("%d blocks come from packs before and %d after", before, after);
}

/* A busy thread that has nothing to do looks less and less often, but if it
   becomes less busy, it does not take many calls until it looks again.  Each
   third look needs the precise clock, twice.  */
static void
test_rest (void)
{
  enum { STEPS = 2000, BUSY = 4, LEAST = 58 };
  exchange (10);
  look (60000, 1);
  go_on ();
  for (int round = 0; round < 8; round++)
    {
      /* It was busier before.  */
      for (int i = 0; i < 300; i++)
	{
	  clock_ms++;
	  exchange (10 * BUSY);
	}
      for (int i = 0; i < STEPS; i++)
	{
	  if (i == STEPS / 2)
	    precise = coarse = 0;
	  clock_ms++;
	  exchange (BUSY);
	}
      /* Twice as many as there should be.  */
      if (precise > 2 * 2 * (STEPS / 2 / LEAST / 3 + 1))
	FAIL ("the precise clock was read %d times in %d ms", precise,
	      STEPS / 2);
      if (precise == 0)
	FAIL ("no look in %d ms", STEPS / 2);
      /* About 8 times in each rest, and never more than twice that.  */
      if (coarse > 2 * 8 * (STEPS / 2 / LEAST + 1))
	FAIL ("the clock was read %d times in %d ms", coarse, STEPS / 2);
      /* Not at the same place each time.  */
      for (int i = 0; i < round * 5; i++)
	{
	  clock_ms += i % BUSY == 0;
	  exchange (1);
	}
      int calls = 0;
      for (precise = 0; precise == 0 && calls < 1000; calls++)
	{
	  clock_ms += 1000;
	  exchange (1);
	}
      /* It skips up to as many as in a quarter of the rest.  */
      if (calls > LEAST / 4 * BUSY)
	FAIL ("%d calls until the next look", calls);
    }
}

/* A thread that has read the clock at the same step as the one that has begun
   to watch the packs, or before, does not find that they were not needed.  */
static pthread_barrier_t barrier;

static void *
look_too (void *arg)
{
  late = (uintptr_t) arg;
  exchange (1);
  for (int i = 0; i < 3; i++)
    {
      pthread_barrier_wait (&barrier);
      pthread_barrier_wait (&barrier);
      exchange (300);
      pthread_barrier_wait (&barrier);
    }
  return NULL;
}

static void
test_step (void)
{
  enum { FEW = 6 * PACK };
  one_part = true;
  exchange (10);
  /* Each thread looks at each third step, so try all pairs.  If there are packs
     in the bin of another size, the threads look at the two in turn, so try all
     again after one more look.  */
  for (uintptr_t i = 0; i < 12; i++)
    {
      pthread_t t;
      if (i == 6)
	look (10, 1);
      clock_ms += REST;
      exchange (300);
      CHECK (pthread_barrier_init (&barrier, NULL, 2) == 0);
      CHECK (pthread_create (&t, NULL, look_too, (void *) (i % 6 / 3)) == 0);
      for (int j = 0; j < 3; j++)
	{
	  /* The packs are needed at each step.  */
	  for (int k = 0; k < 3; k++)
	    {
	      allocate (FEW);
	      free_shuffled (FEW);
	    }
	  pthread_barrier_wait (&barrier);
	  clock_ms += REST;
	  exchange (300);
	  int before = from_packs (FEW);
	  pthread_barrier_wait (&barrier);
	  pthread_barrier_wait (&barrier);
	  int after = from_packs (FEW);
	  if (after < before - PACK / 2)
	    FAIL ("%d blocks come from packs before and %d after the look of a"
		  " thread %d ms late", before, after, (int) (i % 6 / 3));
	}
      CHECK (pthread_join (t, NULL) == 0);
    }
}

/* The blocks of a pack of which some are back count as free, and malloc_trim
   puts the others back too.  */
static void
test_going (void)
{
  exchange (10);
  /* What is in use cannot be less than 0.  */
  CHECK (xmalloc (100000) != NULL);
  malloc_trim (0);
  size_t before = mallinfo2 ().uordblks;
  /* The packs of the thread have their turn first.  */
  look (100, 30);
  learn ();
  look (100, 1);
  size_t used = mallinfo2 ().uordblks;
  /* The first steps can go by without a look.  */
  for (int i = 0; i < 600; i++)
    {
      clock_ms++;
      exchange (1);
      size_t now = mallinfo2 ().uordblks;
      if (now != used)
	FAIL ("%zu bytes in use before and %zu after", used, now);
      if (i % 10 != 0)
	continue;
      int status;
      pid_t pid = fork ();
      CHECK (pid >= 0);
      if (pid == 0)
	{
	  malloc_trim (0);
	  struct mallinfo2 after = mallinfo2 ();
	  if (after.uordblks != before || after.ordblks > 1000)
	    FAIL ("%zu bytes in use before, %zu after malloc_trim and %zu free"
		  " blocks", before, after.uordblks, after.ordblks);
	  _exit (0);
	}
      CHECK (waitpid (pid, &status, 0) == pid && status == 0);
    }
}

/* A thread that has not used its packs of a size for a minute gives them back,
   and starts with a few blocks after that.  They count as used.  */
static void
test_own (void)
{
  exchange (10);
  look (60000, 1);
  /* At first, they go back to make up for the slab.  */
  for (int i = 0; i < 3; i++)
    {
      allocate (OWN);
      free_shuffled (OWN);
      look (100, 1);
    }
  size_t before = mallinfo2 ().uordblks;
  look (30000, 1);
  exchange (100);
  size_t early = mallinfo2 ().uordblks;
  if (early + OWN * SIZE / 2 < before)
    FAIL ("%zu bytes in use before and %zu after half a minute", before, early);
  look (60000, 1);
  go_on ();
  look (60000, 1);
  go_on ();
  size_t after = mallinfo2 ().uordblks;
  if (after + OWN * SIZE * 3 / 4 > before)
    FAIL ("%zu bytes in use before and %zu after a minute", before, after);
  CHECK (xmalloc (SIZE) != NULL);
  size_t one = mallinfo2 ().uordblks;
  if (one > after + 8 * SIZE)
    FAIL ("%zu bytes in use before and %zu after one malloc", after, one);
}

/* The packs that a thread has emptied in this way are used again.  */
static void
test_own_packs (void)
{
  enum { SIZES = 30 };
  int before = 0;
  exchange (10);
  for (int round = 0; round < 160; round++)
    {
      for (int s = 0; s < SIZES; s++)
	{
	  for (int i = 0; i < OWN; i++)
	    p[i] = xmalloc (64 + s * 16);
	  for (int i = 0; i < OWN; i++)
	    free (p[i]);
	}
      look (60000, 1);
      go_on ();
      if (round == 10)
	before = metas;
    }
  if (metas > before + 1)
    FAIL ("%d maps for packs after 10 rounds, %d after 160", before, metas);
  /* That they were put back was not for lack of room in the bin.  */
  allocate (N);
  free_shuffled (N);
  CHECK_PACKS (N, 0, OWN * 3);
}

/* A thread that needs new slabs puts as many blocks of other sizes back, so that
   the program does not need the memory of all sizes together.  */
static void
test_room (void)
{
  enum { BYTES = 8 << 20, SIZES = 20 };
  static void *q[BYTES / 1024];
  size_t before = mallinfo2 ().arena, most = 0;
  for (int s = 0; s < SIZES; s++)
    {
      size_t size = 1024 + s * 512;
      int n = BYTES / size;
      for (int round = 0; round < 3; round++)
	{
	  for (int i = 0; i < n; i++)
	    q[i] = xmalloc (size);
	  size_t now = mallinfo2 ().arena;
	  most = now > most ? now : most;
	  for (int i = 0; i < n; i++)
	    free (q[i * 7919L % n]);
	}
    }
  if (most > before + 8 * (size_t) BYTES)
    FAIL ("the heap has %zu bytes for %d", most, (int) BYTES);
}

/* One look at a time, so many packs go in the bins of all sizes and parts, also
   those of threads that have ended.  */
static void *
learn_thread (void *arg)
{
  void **q = arg;
  for (int round = 0; round < 3; round++)
    {
      for (int i = 0; i < N; i++)
	q[i] = xmalloc (SIZE);
      for (int i = 0; i < N; i++)
	free (q[i]);
    }
  pthread_barrier_wait (&barrier);
  return NULL;
}

static void
test_parts (void)
{
  enum { THREADS = 4 };
  static void *q[THREADS][N];
  pthread_t t[THREADS];
  exchange (10);
  CHECK (pthread_barrier_init (&barrier, NULL, THREADS) == 0);
  /* The first time, the last thread of a part gives everything back.  */
  for (int round = 0; round < 2; round++)
    {
      for (int i = 0; i < THREADS; i++)
	CHECK (pthread_create (&t[i], NULL, learn_thread, q[i]) == 0);
      for (int i = 0; i < THREADS; i++)
	CHECK (pthread_join (t[i], NULL) == 0);
    }
  size_t before = mallinfo2 ().ordblks;
  CHECK (before > N * 3 / 4);
  for (int i = 0; i < 200; i++)
    look (1000, 1);
  go_on ();
  size_t after = mallinfo2 ().ordblks;
  /* At most one slab of 64 KiB is left in each bin: of TICK, of SIZE in each
     part, and one of 320 bytes for the threads.  */
  if (after > 65536 / TICK + 65536 / 320 + (THREADS + 1) * 65536 / SIZE + 100)
    FAIL ("%zu free blocks before and %zu after", before, after);
}

/* A slab without used blocks goes too if nobody needs it, and if that was a
   mistake, only after a longer time.  */
static bool
slab_went (char *slab)
{
  /* This has room only where the slab of 1 MiB was.  */
  char *big = xmalloc (900 << 10);
  bool went = big < slab + (900 << 10) && big + (900 << 10) > slab;
  free (big);
  return went;
}

static void *
slab_thread (void *arg)
{
  /* Not a full pack, from which the bin would learn too.  */
  free (xmalloc (8000));
  return arg;
}

static void
test_idle_slab (void)
{
  CHECK (mallopt (M_MMAP_THRESHOLD, 32 << 20) == 1);
  /* The threads below use the part and the arena of this one.  */
  CHECK (mallopt (M_ARENA_MAX, 1) == 1);
  exchange (10);
  char *slab = xmalloc (60000);
  /* So that the slab is not next to the top.  */
  void *end = xmalloc (100 << 10);
  free (slab);
  if (slab_went (slab))
    FAIL ("the slab has gone at once");
  /* First the packs of the thread go, then the slab.  */
  for (int i = 0; i < 4; i++)
    {
      look (70000, 1);
      go_on ();
    }
  if (!slab_went (slab))
    FAIL ("the slab is still there");
  /* Needed once in 1.5 s, it goes too early several times: after a few ms, then
     after at least twice that, and so on.  A slab has 15 free blocks.  */
  size_t before = 0, after = 0;
  for (int i = 0; i < 15; i++)
    {
      pthread_t t;
      CHECK (pthread_create (&t, NULL, slab_thread, NULL) == 0);
      CHECK (pthread_join (t, NULL) == 0);
      before = mallinfo2 ().ordblks;
      go_on ();
      after = mallinfo2 ().ordblks;
    }
  if (after + 8 < before)
    FAIL ("the slab goes each time");
  free (end);
}

/* The memory of one arena goes back in small steps, one soon after the other,
   also if there are many others that have none, and nobody uses them, or if
   somebody still frees a block each second.  */
enum { WAITING = 8, BLOCKS = 600, LARGE = 100 << 10 };
static char *large[BLOCKS];

static size_t
large_resident (void)
{
  uintptr_t ps = getpagesize (), lo = UINTPTR_MAX, hi = 0;
  size_t n = 0;
  for (int i = 0; i < BLOCKS; i++)
    {
      lo = (uintptr_t) large[i] < lo ? (uintptr_t) large[i] : lo;
      hi = (uintptr_t) large[i] > hi ? (uintptr_t) large[i] : hi;
    }
  for (uintptr_t a = lo & -ps; a < hi; a += ps)
    {
      unsigned char in;
      n += mincore ((void *) a, 1, &in) == 0 && (in & 1) != 0;
    }
  return n * ps;
}

static void *
wait_with_arena (void *arg)
{
  if (arg != NULL)
    for (int i = 0; i < BLOCKS; i++)
      memset (large[i] = xmalloc (LARGE), 1, LARGE);
  else
    free (xmalloc (LARGE));
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  return NULL;
}

static void
one_arena (bool used)
{
  /* The last one stays, so that the others are not at the end of the heap.  */
  enum { LEFT = BLOCKS - 1, EACH = 1000, STEPS = 10 * EACH, PAUSES = 8 };
  int left = LEFT;
  const char *budget = getenv ("GLIBC_TUNABLES");
  if (budget != NULL && strstr (budget, "trim_overhead=0") != NULL)
    UNSUPPORTED ("without a budget, nothing goes back");
  prctl (PR_SET_THP_DISABLE, 1, 0, 0, 0);
  pthread_t t[WAITING];
  CHECK (mallopt (M_ARENA_MAX, 2 * WAITING) == 1);
  exchange (10);
  CHECK (pthread_barrier_init (&barrier, NULL, WAITING + 1) == 0);
  for (int i = 0; i < WAITING; i++)
    CHECK (pthread_create (&t[i], NULL, wait_with_arena,
			   i == WAITING / 2 ? t : NULL) == 0);
  pthread_barrier_wait (&barrier);
  size_t before = large_resident ();
  while (left > (used ? PAUSES + STEPS / EACH : 0))
    free (large[--left]);
  /* To release 2 MiB takes 1 ms, so that it can do so each 100 ms, after more
     than the minute for which uses are remembered.  */
  cost = 1;
  for (int i = 0; i < PAUSES; i++)
    {
      clock_ms += 10000;
      if (left > 0)
	free (large[--left]);
      for (int j = 0; j < 30; j++)
	{
	  clock_ms++;
	  exchange (4);
	}
    }
  for (int i = 0; i < STEPS; i++)
    {
      clock_ms++;
      if (i % EACH == 0 && left > 0)
	free (large[--left]);
      exchange (4);
    }
  cost = 0;
  size_t after = large_resident ();
  if (after > before / 4)
    FAIL ("%zu bytes are resident before and %zu after", before, after);
  pthread_barrier_wait (&barrier);
  for (int i = 0; i < WAITING; i++)
    CHECK (pthread_join (t[i], NULL) == 0);
}

static void
test_one_arena (void)
{
  one_arena (false);
}

static void
test_used_arena (void)
{
  one_arena (true);
}

/* Threads that share large blocks take their slabs from the arena of one of
   them.  If that one ends, not each slab that is freed goes back to the
   system.  */
static void *
make_and_end (void *arg)
{
  pthread_barrier_wait (&barrier);
  free (xmalloc (60000));
  pthread_barrier_wait (&barrier);
  return arg;
}

static void *
use_shared (void *arg)
{
  enum { BLOCKS = 90 };
  static char *q[BLOCKS];
  struct rusage before, after;
  free (xmalloc (100));
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  if (arg != NULL)
    for (int i = 0; i < 110; i++)
      {
	if (i == 10)
	  CHECK (getrusage (RUSAGE_SELF, &before) == 0);
	for (int k = 0; k < BLOCKS; k++)
	  *(q[k] = xmalloc (60000)) = 1;
	for (int k = 0; k < BLOCKS; k++)
	  free (q[k]);
      }
  if (arg != NULL)
    {
      CHECK (getrusage (RUSAGE_SELF, &after) == 0);
      long n = after.ru_minflt - before.ru_minflt;
      if (n > 100 * BLOCKS / 10)
	FAIL ("%ld page faults", n);
    }
  pthread_barrier_wait (&barrier);
  return NULL;
}

static void
test_shared_end (void)
{
  enum { THREADS = 6 };
  const char *budget = getenv ("GLIBC_TUNABLES");
  if (budget != NULL && strstr (budget, "trim_overhead=0") != NULL)
    UNSUPPORTED ("without a budget, each slab goes back");
  pthread_t t[THREADS], first;
  one_part = true;
  CHECK (prctl (PR_SET_THP_DISABLE, 1, 0, 0, 0) == 0);
  CHECK (pthread_barrier_init (&barrier, NULL, THREADS + 1) == 0);
  CHECK (pthread_create (&first, NULL, make_and_end, NULL) == 0);
  for (int i = 0; i < THREADS; i++)
    CHECK (pthread_create (&t[i], NULL, use_shared, i == 0 ? &t : NULL) == 0);
  CHECK (pthread_join (first, NULL) == 0);
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  for (int i = 0; i < THREADS; i++)
    CHECK (pthread_join (t[i], NULL) == 0);
}

/* All blocks come from malloc.c, and no thread has a part.  */
static void
test_no_part (void)
{
  CHECK (setenv ("GLIBC_TUNABLES", "glibc.malloc.tcache_count=0", 1) == 0);
  execl ("/proc/self/exe", "tst-small-learn", "no_part_again", NULL);
  FAIL ("cannot run the test again");
}

static void
test_no_part_again (void)
{
  for (int i = 0; i < 1000; i++)
    {
      clock_ms++;
      exchange (10);
    }
}

/* The library has not too many variables of threads for dlopen.  */
static void
test_dlopen (void)
{
  Dl_info info;
  CHECK (dladdr ((void *) malloc, &info) != 0);
  CHECK (setenv ("HYMALLOC_TEST_LIBRARY", info.dli_fname, 1) == 0);
  CHECK (unsetenv ("LD_PRELOAD") == 0);
  execl ("/proc/self/exe", "tst-small-learn", "dlopen_again", NULL);
  FAIL ("cannot run the test again");
}

static void
test_dlopen_again (void)
{
  if (dlopen (getenv ("HYMALLOC_TEST_LIBRARY"), RTLD_NOW) == NULL)
    FAIL ("%s", dlerror ());
}

#define T(name) { #name, test_##name }
static const struct { const char *name; void (*test) (void); } tests[]
  = { T (keep), T (trim), T (wait), T (half), T (other_size),
      T (budget), T (sizes), T (rest), T (step), T (going), T (own), T (own_packs),
      T (room), T (parts), T (idle_slab),
      T (one_arena), T (used_arena), T (shared_end),
      T (no_part), T (dlopen), T (no_part_again), T (dlopen_again) };
enum { TESTS = sizeof tests / sizeof tests[0], AGAIN = 2 };

int
main (int argc, char **argv)
{
  int failed = 0;
  if (argc != 2 || strcmp (argv[1], "dlopen_again") != 0)
    check_hymalloc ();
  if (no_slabs () && argc != 2)
    UNSUPPORTED ("small blocks do not come from slabs");
  for (int i = 0; i < TESTS; i++)
    if (argc == 2 && strcmp (argv[1], tests[i].name) == 0)
      {
	alarm (100);
	tests[i].test ();
	return 0;
      }
  CHECK (argc == 1);
  /* Not the last ones, which other ones run.  */
  for (int i = 0; i < TESTS - AGAIN; i++)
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
      if (status != 0 && !(WIFEXITED (status) && WEXITSTATUS (status) == 77))
	{
	  printf ("%s: status %#x\n", tests[i].name, status);
	  failed++;
	}
    }
  return failed > 0;
}

/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   A soak test: threads allocate, reallocate and free blocks of all
   sizes at random, also blocks that other threads allocated.  Every
   block carries a pattern that is checked before the block is freed or
   reallocated, so that memory that malloc released or handed out twice
   while it was in use shows up.  From time to time, all threads free
   most blocks and stay idle, so that idle memory is released and then
   used again; short threads come and go; and the process forks.

   The test runs for HYMALLOC_SOAK_SECONDS seconds (default 10) and
   prints the number of operations.  At the end, all memory is freed and
   the memory still in use must be small.  */

#include "test.h"
#include <malloc.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>

#define NSLOTS 4096
#define NTHREADS 8
/* Blocks up to this size carry the pattern in every byte, larger ones
   at both ends and at the start of every 4 KiB.  */
#define FULL_SIZE 4096
#define EDGE 256
#define STEP 4096
#define MARK 16

struct slot
{
  pthread_mutex_t lock;
  unsigned char *p;
  size_t n;
  uint32_t seed;
};

static struct slot slots[NSLOTS];
static atomic_bool stop;
/* Set by the controller: 1 makes the workers free blocks only, 2 makes
   them sleep.  */
static atomic_int phase;
static unsigned long total_ops;
static pthread_mutex_t total_lock = PTHREAD_MUTEX_INITIALIZER;

static uint64_t
rng (uint64_t *x)
{
  *x ^= *x << 13;
  *x ^= *x >> 7;
  *x ^= *x << 17;
  return *x;
}

/* The pattern is never 0, so that a page that was released and reads as
   zeros does not pass.  */
static inline unsigned char
pattern (uint32_t seed, size_t i)
{
  return 1 + (unsigned char) ((seed + i * 131u) % 255u);
}

static void
fill_range (unsigned char *p, uint32_t seed, size_t from, size_t to)
{
  for (size_t i = from; i < to; i++)
    p[i] = pattern (seed, i);
}

static void
check_range (const unsigned char *p, uint32_t seed, size_t from, size_t to,
	     size_t n)
{
  for (size_t i = from; i < to; i++)
    if (p[i] != pattern (seed, i))
      FAIL ("block %p of %zu bytes: byte %zu is %#x, expected %#x",
	    (void *) p, n, i, p[i], pattern (seed, i));
}

/* Write the pattern of a block of N bytes.  */
static void
fill (unsigned char *p, size_t n, uint32_t seed)
{
  if (n <= FULL_SIZE)
    {
      fill_range (p, seed, 0, n);
      return;
    }
  fill_range (p, seed, 0, EDGE);
  for (size_t o = STEP; o + MARK <= n; o += STEP)
    fill_range (p, seed, o, o + MARK);
  fill_range (p, seed, n - EDGE, n);
}

/* Check the pattern of a block that was filled with N bytes, in its
   first UPTO bytes.  */
static void
verify (const unsigned char *p, size_t n, uint32_t seed, size_t upto)
{
  if (n <= FULL_SIZE)
    {
      check_range (p, seed, 0, upto < n ? upto : n, n);
      return;
    }
  check_range (p, seed, 0, upto < EDGE ? upto : EDGE, n);
  for (size_t o = STEP; o + MARK <= n && o + MARK <= upto; o += STEP)
    check_range (p, seed, o, o + MARK, n);
  if (upto >= n)
    check_range (p, seed, n - EDGE, n, n);
}

static size_t
random_size (uint64_t *x)
{
  uint64_t r = rng (x);
  unsigned int kind = r % 100;
  r >>= 8;
  if (kind < 60)
    return 1 + r % 512;
  if (kind < 90)
    return 512 + r % (64 << 10);
  if (kind < 99)
    return (64 << 10) + r % (1 << 20);
  return (1 << 20) + r % (3 << 20);
}

/* Allocate N bytes in one of the ways of the API and write the pattern.  */
static unsigned char *
allocate (uint64_t *x, size_t n, uint32_t seed)
{
  uint64_t r = rng (x);
  unsigned char *p;
  size_t align = (size_t) 16 << ((r >> 8) % 12);

  switch (r % 8)
    {
    case 0:
      p = calloc (1, n);
      CHECK (p != NULL);
      /* calloc must return zeros, also from memory that was used.  */
      for (size_t i = 0; i < n; i += (n <= (64 << 10) ? 1 : 509))
	if (p[i] != 0)
	  FAIL ("calloc (1, %zu): byte %zu is %#x", n, i, p[i]);
      if (p[n - 1] != 0)
	FAIL ("calloc (1, %zu): last byte is %#x", n, p[n - 1]);
      break;
    case 1:
      p = memalign (align, n);
      CHECK (p != NULL && ((uintptr_t) p & (align - 1)) == 0);
      break;
    case 2:
      {
	void *q;
	CHECK (posix_memalign (&q, align, n) == 0);
	p = q;
	CHECK (((uintptr_t) p & (align - 1)) == 0);
      }
      break;
    default:
      p = malloc (n);
      CHECK (p != NULL);
      break;
    }
  CHECK (malloc_usable_size (p) >= n);
  fill (p, n, seed);
  return p;
}

/* One operation on a random slot.  With FREE_ONLY, only free.  */
static void
operate (uint64_t *x, int free_only)
{
  uint64_t r = rng (x);
  struct slot *s = &slots[r % NSLOTS];
  r >>= 16;

  pthread_mutex_lock (&s->lock);
  if (s->p != NULL)
    {
      verify (s->p, s->n, s->seed, s->n);
      if (!free_only && r % 4 == 0)
	{
	  size_t m = random_size (x);
	  unsigned char *q = realloc (s->p, m);
	  CHECK (q != NULL);
	  verify (q, s->n, s->seed, m < s->n ? m : s->n);
	  s->p = q;
	  s->n = m;
	  s->seed = (uint32_t) rng (x);
	  fill (q, m, s->seed);
	}
      else
	{
	  free (s->p);
	  s->p = NULL;
	}
    }
  else if (!free_only)
    {
      s->n = random_size (x);
      s->seed = (uint32_t) rng (x);
      s->p = allocate (x, s->n, s->seed);
    }
  pthread_mutex_unlock (&s->lock);
}

static void
sleep_ms (unsigned int ms)
{
  struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
  nanosleep (&ts, NULL);
}

static void *
worker (void *arg)
{
  uint64_t x = ((uintptr_t) arg + 1) * 0x9e3779b97f4a7c15ull;
  unsigned long ops = 0;

  while (!atomic_load_explicit (&stop, memory_order_relaxed))
    {
      int ph = atomic_load_explicit (&phase, memory_order_relaxed);
      if (ph == 2)
	{
	  /* While the others are idle, one thread frees a large block now
	     and then, as a program that is almost idle would.  */
	  if ((uintptr_t) arg == 0)
	    free (malloc (128 << 10));
	  sleep_ms (10);
	  continue;
	}
      operate (&x, ph == 1);
      ops++;
    }

  pthread_mutex_lock (&total_lock);
  total_ops += ops;
  pthread_mutex_unlock (&total_lock);
  return NULL;
}

/* A thread that does a little work and exits.  strerror gives it a
   buffer that the C library frees when the thread is gone.  */
static void *
short_thread (void *arg)
{
  uint64_t x = (uintptr_t) arg * 0x2545f4914f6cdd1dull + 1;
  CHECK (strerror (100000 + (int) (x % 1000)) != NULL);
  for (int i = 0; i < 50; i++)
    operate (&x, 0);
  return NULL;
}

/* In a child of fork, malloc must work whatever the other threads were
   doing.  The slots are not used: their locks may be held.  */
static void
child_work (uint64_t seed)
{
  uint64_t x = seed | 1;
  for (int i = 0; i < 100; i++)
    {
      size_t n = random_size (&x);
      uint32_t s = (uint32_t) rng (&x);
      unsigned char *p = allocate (&x, n, s);
      verify (p, n, s, n);
      size_t m = random_size (&x);
      p = realloc (p, m);
      if (p == NULL)
	_exit (2);
      verify (p, n, s, m < n ? m : n);
      free (p);
    }
  _exit (0);
}

int
main (void)
{
  check_hymalloc ();

  const char *env = getenv ("HYMALLOC_SOAK_SECONDS");
  int seconds = env != NULL ? atoi (env) : 10;
  alarm (seconds * 3 + 120);

  for (int i = 0; i < NSLOTS; i++)
    pthread_mutex_init (&slots[i].lock, NULL);

  pthread_t t[NTHREADS];
  for (uintptr_t i = 0; i < NTHREADS; i++)
    CHECK (pthread_create (&t[i], NULL, worker, (void *) i) == 0);

  struct timespec start, now;
  clock_gettime (CLOCK_MONOTONIC, &start);
  uint64_t x = 0x1234567 ^ (uint64_t) start.tv_nsec;
  unsigned long forks = 0, threads = 0, waves = 0;
  static const unsigned int idle_ms[] = { 0, 30, 300, 1500 };

  for (unsigned int tick = 1;; tick++)
    {
      clock_gettime (CLOCK_MONOTONIC, &now);
      if (now.tv_sec - start.tv_sec > seconds
	  || (now.tv_sec - start.tv_sec == seconds
	      && now.tv_nsec >= start.tv_nsec))
	break;
      sleep_ms (100);

      pthread_t s;
      CHECK (pthread_create (&s, NULL, short_thread,
			     (void *) (uintptr_t) tick) == 0);
      CHECK (pthread_join (s, NULL) == 0);
      threads++;

      if (tick % 5 == 0)
	{
	  pid_t pid = fork ();
	  CHECK (pid >= 0);
	  if (pid == 0)
	    child_work (rng (&x));
	  int status;
	  CHECK (waitpid (pid, &status, 0) == pid);
	  if (!WIFEXITED (status) || WEXITSTATUS (status) != 0)
	    FAIL ("child ended with status %#x", status);
	  forks++;
	}

      /* A wave: free most blocks, stay idle, then go on.  */
      if (tick % 20 == 0)
	{
	  atomic_store_explicit (&phase, 1, memory_order_relaxed);
	  sleep_ms (300);
	  atomic_store_explicit (&phase, 2, memory_order_relaxed);
	  sleep_ms (idle_ms[rng (&x) % 4]);
	  atomic_store_explicit (&phase, 0, memory_order_relaxed);
	  waves++;
	}
    }

  atomic_store_explicit (&stop, true, memory_order_relaxed);
  for (int i = 0; i < NTHREADS; i++)
    CHECK (pthread_join (t[i], NULL) == 0);

  for (int i = 0; i < NSLOTS; i++)
    if (slots[i].p != NULL)
      {
	verify (slots[i].p, slots[i].n, slots[i].seed, slots[i].n);
	free (slots[i].p);
      }

  int arenas = count_arenas ();
  struct mallinfo2 mi = mallinfo2 ();
  struct rusage ru;
  getrusage (RUSAGE_SELF, &ru);
  printf ("%lu operations, %lu waves, %lu threads, %lu forks, %d arenas, "
	  "%ld page faults, %zu bytes in use at the end\n",
	  total_ops, waves, threads, forks, arenas, ru.ru_minflt,
	  (size_t) mi.uordblks);
  /* What stays in use is the cache of this thread and the buffers of
     stdio, not what the threads allocated.  */
  if (mi.uordblks > (4 << 20))
    FAIL ("%zu bytes are still in use", (size_t) mi.uordblks);
  return 0;
}

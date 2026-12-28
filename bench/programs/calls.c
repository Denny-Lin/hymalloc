/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   calls MODE THREADS SEED: time every malloc, with writing the block, and
   every free of a load for one second, after 300 ms of the same load that
   do not count.  The order and the sizes depend only on the arguments.
   MODE is

   tiny   every thread keeps 20000 blocks of 16 to 512 bytes and replaces
	  random ones
   mix    the same, but every fourth block has 16 to 4000 bytes
   burst  every thread allocates 2000 blocks of 16 to 1000 bytes, then frees
	  them in the same order, and so on
   peak   every thread allocates 20000 blocks of 16 to 4000 bytes, then frees
	  them in random order, and so on
   cross  half of the threads allocate blocks of 16 to 512 bytes and pass
	  them in batches of 100 to another thread, which frees them
   large  every thread keeps 8 blocks of 256 KiB to 8 MiB and replaces random
	  ones; only the first byte of every 4 KiB is written.  Most of them
	  come from free memory, since malloc learns not to map them, unless
	  the tunable mmap_threshold is set
   clock  nothing: prints the step of the clock in ns, 1 if it is not more

   A block is read before it is freed, as programs do.  With one thread the
   program does not start another.  Prints the pairs of calls per second, then
   p99, p99.9 and p99.99 in ns for malloc and free.  A pair also has the time to
   read the clock and to choose the block, so that differences between libraries
   look smaller than they are.  */

#include <pthread.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { MAX_THREADS = 8, LIVE = 20000, LARGE_LIVE = 8, BURST = 2000,
       BATCH = 100, RING = 64 };
enum mode { TINY, MIX, BURSTS, PEAK, CROSS, LARGE, CLOCK };

/* Counts of calls by their time: 64 steps between a power of 2 and the next,
   so that a value is at most 1/64 too small.  */
enum { STEPS = 64, BINS = STEPS * 36 };

struct calls
{
  unsigned bin[BINS];
  long count;
};

struct worker
{
  struct calls m, f;
  double seconds;
  unsigned long x;
  int id;
  long started, ended;
} __attribute__ ((aligned (128)));

static struct worker w[MAX_THREADS];
static struct ring
{
  void *batch[RING][BATCH];
  unsigned long in __attribute__ ((aligned (128)));
  unsigned long out __attribute__ ((aligned (128)));
  int stop;
} ring[MAX_THREADS / 2];
static enum mode mode;
static int threads;
static pthread_barrier_t go;

static long
now (void)
{
  struct timespec t;
  clock_gettime (CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000000000L + t.tv_nsec;
}

static inline unsigned long
rnd (struct worker *me, unsigned long n)
{
  me->x ^= me->x << 13;
  me->x ^= me->x >> 7;
  me->x ^= me->x << 17;
  return (me->x >> 11) % n;
}

static inline int
bin_of (unsigned long ns)
{
  if (ns < STEPS)
    return ns;
  int shift = 63 - __builtin_clzl (ns) - 6;
  int b = (shift + 1) * STEPS + (int) (ns >> shift) - STEPS;
  return b < BINS ? b : BINS - 1;
}

static double
bin_value (int b)
{
  if (b < STEPS)
    return b;
  return (double) ((unsigned long) (b % STEPS + STEPS) << (b / STEPS - 1));
}

static inline void
note (struct calls *c, long ns)
{
  c->bin[bin_of (ns)]++;
  c->count++;
}

static inline size_t
size (struct worker *me)
{
  if (mode == LARGE)
    return (256UL << 10) + rnd (me, (8UL << 20) - (256UL << 10));
  if (mode == BURSTS)
    return 16 + rnd (me, 985);
  if (mode == PEAK || (mode == MIX && rnd (me, 4) == 0))
    return 16 + rnd (me, 3985);
  return 16 + rnd (me, 497);
}

static inline void *
timed_malloc (struct worker *me, struct calls *c)
{
  size_t n = size (me);
  long t = now ();
  char *p = malloc (n);
  if (p == NULL)
    abort ();
  if (mode == LARGE)
    for (size_t i = 0; i < n; i += 4096)
      p[i] = 1;
  else
    memset (p, 1, n);
  note (c, now () - t);
  return p;
}

static inline void
timed_free (struct calls *c, void *p)
{
  /* Not counted: brings the block into the cache.  */
  if (*(volatile char *) p != 1)
    abort ();
  long t = now ();
  free (p);
  note (c, now () - t);
}

static void
replace (struct worker *me, void **a, struct calls *m, struct calls *f, long ns)
{
  int live = mode == LARGE ? LARGE_LIVE : LIVE, group = mode == LARGE ? 1 : 64;
  long end = now () + ns;
  do
    for (int k = 0; k < group; k++)
      {
	int i = rnd (me, live);
	timed_free (f, a[i]);
	a[i] = timed_malloc (me, m);
      }
  while (now () < end);
}

static void
burst (struct worker *me, void **a, struct calls *m, struct calls *f, long ns)
{
  long end = now () + ns;
  do
    {
      for (int i = 0; i < BURST; i++)
	a[i] = timed_malloc (me, m);
      for (int i = 0; i < BURST; i++)
	timed_free (f, a[i]);
    }
  while (now () < end);
}

static void
peak (struct worker *me, void **a, struct calls *m, struct calls *f, long ns)
{
  long end = now () + ns;
  do
    {
      for (int i = 0; i < LIVE; i++)
	a[i] = timed_malloc (me, m);
      for (int i = LIVE; i > 0; i--)
	{
	  int k = rnd (me, i);
	  timed_free (f, a[k]);
	  a[k] = a[i - 1];
	}
    }
  while (now () < end);
}

static void
produce (struct worker *me, struct ring *r, struct calls *m, long ns)
{
  long end = now () + ns;
  unsigned long in = r->in;
  do
    {
      while (in - __atomic_load_n (&r->out, __ATOMIC_ACQUIRE) == RING)
	sched_yield ();
      for (int i = 0; i < BATCH; i++)
	r->batch[in % RING][i] = timed_malloc (me, m);
      __atomic_store_n (&r->in, ++in, __ATOMIC_RELEASE);
    }
  while (now () < end);
  __atomic_store_n (&r->stop, 1, __ATOMIC_RELEASE);
}

static void
consume (struct ring *r, struct calls *f)
{
  for (unsigned long out = r->out;;)
    {
      int stop = __atomic_load_n (&r->stop, __ATOMIC_ACQUIRE);
      if (__atomic_load_n (&r->in, __ATOMIC_ACQUIRE) == out)
	{
	  if (stop)
	    break;
	  sched_yield ();
	  continue;
	}
      for (int i = 0; i < BATCH; i++)
	timed_free (f, r->batch[out % RING][i]);
      __atomic_store_n (&r->out, ++out, __ATOMIC_RELEASE);
    }
}

static void
round_of (struct worker *me, void **a, struct calls *m, struct calls *f,
	  long ns)
{
  struct ring *r = &ring[me->id / 2];
  if (mode == CROSS && me->id % 2)
    consume (r, f);
  else if (mode == CROSS)
    produce (me, r, m, ns);
  else if (mode == BURSTS)
    burst (me, a, m, f, ns);
  else if (mode == PEAK)
    peak (me, a, m, f, ns);
  else
    replace (me, a, m, f, ns);
}

static void *
work (void *arg)
{
  struct worker *me = arg;
  static struct calls unused[MAX_THREADS];
  struct calls *u = &unused[me->id];
  static void *blocks[MAX_THREADS][LIVE];
  void **a = blocks[me->id];
  int live = mode == LARGE ? LARGE_LIVE
	     : mode == TINY || mode == MIX ? LIVE : 0;
  for (int i = 0; i < live; i++)
    a[i] = timed_malloc (me, u);
  pthread_barrier_wait (&go);
  round_of (me, a, u, u, 300000000);
  pthread_barrier_wait (&go);
  if (me->id % 2 == 0)
    ring[me->id / 2].stop = 0;
  pthread_barrier_wait (&go);
  long t = now ();
  me->started = t;
  round_of (me, a, &me->m, &me->f, 1000000000);
  me->ended = now ();
  me->seconds = (me->ended - t) / 1e9;
  return NULL;
}

/* The nearest-rank quantile, represented by the occupied bin's lower bound.
   It is at most 1/64 too small, as in bin_of.  Do not interpolate across empty
   bins: a gap between two populations is not time that any call took.
   combine.py marks times too close to the clock's resolution separately.  */
static double
quantile (int f, long one_in)
{
  long all = 0, seen = 0;
  for (int i = 0; i < threads; i++)
    all += (f ? &w[i].f : &w[i].m)->count;
  for (int b = 0; b < BINS; b++)
    {
      long n = 0;
      for (int i = 0; i < threads; i++)
	n += (f ? &w[i].f : &w[i].m)->bin[b];
      if (n == 0)
	continue;
      long need = all - all / one_in - seen;
      if (n >= need)
	return bin_value (b);
      seen += n;
    }
  return -1;
}

/* The step of the clock.  The time between two reads, with a wait of changing
   length between them, takes all values if the clock is fine, and else only
   multiples of its step, some of them 1 more or less.  */
static int
clock_step (void)
{
  enum { MOST = 1000, READS = 1000000, RARE = READS / 10000 };
  static int count[MOST];
  for (int i = 0; i < READS; i++)
    {
      long t = now ();
      for (volatile int k = i % 64; k > 0; k--)
	;
      t = now () - t;
      if (t < MOST)
	count[t]++;
    }
  int step = MOST, last = -1, row = 0;
  for (int t = 0; t < MOST; t++)
    if (count[t] > RARE)
      {
	row = last == t - 1 ? row + 1 : 1;
	if (row == 4)
	  return 1;
	if (last >= 0 && t - last > 1 && t - last < step)
	  step = t - last;
	last = t;
      }
  return step;
}

int
main (int argc, char **argv)
{
  static const char *const names[] = { "tiny", "mix", "burst", "peak",
				       "cross", "large", "clock" };
  enum { MODES = sizeof names / sizeof names[0] };
  int m = 0;
  if (argc != 4)
    return 2;
  while (m < MODES && strcmp (argv[1], names[m]) != 0)
    m++;
  threads = atoi (argv[2]);
  if (m == MODES || threads < 1 || threads > MAX_THREADS
      || (m == CROSS && threads % 2))
    return 2;
  mode = m;
  if (mode == CLOCK)
    {
      printf ("%d\n", clock_step ());
      return 0;
    }
  pthread_t t[MAX_THREADS];
  pthread_barrier_init (&go, NULL, threads);
  for (int i = 0; i < threads; i++)
    {
      w[i].id = i;
      w[i].x = (strtoul (argv[3], NULL, 10) + 1) * 0x9e3779b97f4a7c15UL
	       + i * 0x632be59bd9b4e019UL + 1;
      if (threads == 1)
	work (&w[i]);
      else if (pthread_create (&t[i], NULL, work, &w[i]) != 0)
	return 1;
    }
  double rate = 0;
  long malloc_count = 0, free_count = 0, first = 0, last = 0;
  for (int i = 0; i < threads; i++)
    {
      if (threads > 1)
	pthread_join (t[i], NULL);
      if (w[i].m.count != 0)
	rate += w[i].m.count / w[i].seconds;
      malloc_count += w[i].m.count;
      free_count += w[i].f.count;
      if (i == 0 || w[i].started < first)
        first = w[i].started;
      if (w[i].ended > last)
        last = w[i].ended;
    }
  /* The external comparison retains counts and a common wall interval,
     including consumer drain. The original output remains available. */
  if (getenv ("BENCH_COUNTS") != NULL)
    {
      double elapsed = (last - first) / 1e9;
      printf ("{\"allocation_rate\":%.9f,\"elapsed_s\":%.9f,"
              "\"malloc_count\":%ld,\"free_count\":%ld,\"malloc_ns\":[",
              malloc_count / elapsed, elapsed, malloc_count, free_count);
      printf ("%.0f,%.0f,%.0f],\"free_ns\":[%.0f,%.0f,%.0f]}\n",
              quantile (0, 100), quantile (0, 1000), quantile (0, 10000),
              quantile (1, 100), quantile (1, 1000), quantile (1, 10000));
      return 0;
    }
  printf ("%.0f", rate);
  for (int f = 0; f < 2; f++)
    printf (" %.0f %.0f %.0f", quantile (f, 100), quantile (f, 1000),
	    quantile (f, 10000));
  printf ("\n");
  return 0;
}

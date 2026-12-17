/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   Many threads, each with a large and fragmented heap, and the latency
   of their allocations while memory is released.

   Each of THREADS threads allocates objects until PEAK_MB are in use,
   keeps every PIN_EVERY-th one and frees the others, so that its arena
   holds much free memory between live objects.  Then, for STEADY_S
   seconds, it repeatedly frees a random object of a WORKING_MB working
   set and allocates a new one, touching it.  The latency of one free
   and malloc pair in every 16 is recorded.

   With -t N, another thread calls malloc_trim (0) every N ms, as a
   program or a runtime does today to give such memory back.
   malloc_trim goes through every arena with its lock held, so the
   allocations of the other threads in that arena wait meanwhile.

   One line is printed:

     label,threads,ops_per_s,steady_rss_mb,end_rss_mb,minflt,p99_us,
       p999_us,max_us,trims,trim_max_ms

   steady_rss_mb is the mean resident set size over the steady phase,
   end_rss_mb the size at its end, trims the number of malloc_trim
   calls and trim_max_ms the longest of them.  */

#define _GNU_SOURCE
#include <fcntl.h>
#include <malloc.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#define MIN_SIZE (1 << 10)
#define MAX_SIZE (120 << 10)
#define PIN_EVERY 16
#define LAT_BUCKETS 100000	/* 10 ns each, up to 1 ms.  */
#define LAT_LOG_BUCKETS 27	/* Then [2^I ms, 2^(I+1) ms).  */

static unsigned int first_seed = 12345u;
static int nthreads = 8;
static size_t peak_mb = 256, working_mb = 16;
static double steady_s = 30;
static int trim_ms;
static const char *label = "run";

static pthread_barrier_t barrier;
static atomic_bool in_steady, stop;
static atomic_ulong total_ops;
static atomic_ulong rss_sum, rss_samples;

/* Latency histograms, one per thread, merged at the end.  Static, so
   that recording neither calls malloc nor adds to the resident set
   while the program runs.  */
#define MAX_THREADS 64
static unsigned int hist[MAX_THREADS][LAT_BUCKETS];
static unsigned int hist_log[MAX_THREADS][LAT_LOG_BUCKETS];
static long max_ns[MAX_THREADS];

static void
lat_add (int id, long ns)
{
  long b = ns / 10;
  if (b < LAT_BUCKETS)
    hist[id][b]++;
  else
    {
      int i = 0;
      while (i < LAT_LOG_BUCKETS - 1 && ns >= (2000000L << i))
	i++;
      hist_log[id][i]++;
    }
  if (ns > max_ns[id])
    max_ns[id] = ns;
}

static long
now_ns (void)
{
  struct timespec ts;
  clock_gettime (CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000000000L + ts.tv_nsec;
}

static unsigned long
read_rss (void)
{
  char buf[128];
  int fd = open ("/proc/self/statm", O_RDONLY);
  if (fd < 0)
    goto failed;
  ssize_t n = read (fd, buf, sizeof buf - 1);
  close (fd);
  if (n <= 0)
    goto failed;
  buf[n] = '\0';
  unsigned long size, resident;
  long ps = sysconf (_SC_PAGESIZE);
  if (sscanf (buf, "%lu %lu", &size, &resident) != 2 || ps <= 0 || !resident)
    goto failed;
  return resident * ps;

failed:
  fprintf (stderr, "cannot measure RSS from /proc/self/statm\n");
  exit (1);
}

static size_t
random_size (unsigned int *seed)
{
  size_t size = MIN_SIZE;
  int doublings = rand_r (seed) % 7;
  for (int i = 0; i < doublings; i++)
    size *= 2;
  size += rand_r (seed) % size;
  return size < MAX_SIZE ? size : MAX_SIZE;
}

static void *
xmalloc_touch (size_t size)
{
  char *p = malloc (size);
  if (p == NULL)
    abort ();
  memset (p, 1, size);
  return p;
}

static void *
worker (void *arg)
{
  int id = (int) (long) arg;
  unsigned int seed = first_seed + 7919u * id;
  size_t avg = (MIN_SIZE + MAX_SIZE) / 4;
  size_t npeak = (peak_mb << 20) / avg;
  size_t nwork = (working_mb << 20) / avg;
  void **peak = calloc (npeak, sizeof *peak);
  void **work = calloc (nwork, sizeof *work);
  if (peak == NULL || work == NULL)
    abort ();

  for (size_t i = 0; i < nwork; i++)
    work[i] = xmalloc_touch (random_size (&seed));
  for (size_t i = 0; i < npeak; i++)
    peak[i] = xmalloc_touch (random_size (&seed));
  for (size_t i = 0; i < npeak; i++)
    if (i % PIN_EVERY != 0)
      {
	free (peak[i]);
	peak[i] = NULL;
      }

  pthread_barrier_wait (&barrier);  /* Peaks finished.  */
  pthread_barrier_wait (&barrier);  /* Main has read the initial counters.  */
  unsigned long ops = 0;
  while (!atomic_load_explicit (&stop, memory_order_relaxed))
    {
      for (int k = 0; k < 16; k++)
	{
	  size_t i = rand_r (&seed) % nwork;
	  long t0 = k == 0 ? now_ns () : 0;
	  free (work[i]);
	  work[i] = xmalloc_touch (random_size (&seed));
	  if (k == 0)
	    lat_add (id, now_ns () - t0);
	}
      ops += 16;
    }
  atomic_fetch_add (&total_ops, ops);
  pthread_barrier_wait (&barrier);  /* Finish the last batch of 16.  */
  pthread_barrier_wait (&barrier);  /* Keep objects live for the final RSS.  */

  for (size_t i = 0; i < nwork; i++)
    free (work[i]);
  for (size_t i = 0; i < npeak; i++)
    free (peak[i]);
  free (work);
  free (peak);
  return NULL;
}

static unsigned long trims;
static long trim_max_ns;

static void *
trimmer (void *arg)
{
  (void) arg;
  struct timespec period = { trim_ms / 1000, (trim_ms % 1000) * 1000000L };
  while (!atomic_load (&in_steady) && !atomic_load (&stop))
    nanosleep (&(struct timespec) { 0, 1000000 }, NULL);
  while (!atomic_load (&stop))
    {
      nanosleep (&period, NULL);
      /* Not after the end of the steady phase.  */
      if (atomic_load (&stop))
	break;
      long t0 = now_ns ();
      malloc_trim (0);
      long d = now_ns () - t0;
      trims++;
      if (d > trim_max_ns)
	trim_max_ns = d;
    }
  return NULL;
}

static void *
sampler (void *arg)
{
  (void) arg;
  while (!atomic_load (&stop))
    {
      if (atomic_load (&in_steady))
	{
	  atomic_fetch_add (&rss_sum, read_rss ());
	  atomic_fetch_add (&rss_samples, 1);
	}
      nanosleep (&(struct timespec) { 0, 10000000 }, NULL);
    }
  return NULL;
}

int
main (int argc, char **argv)
{
  int opt;
  while ((opt = getopt (argc, argv, "n:p:w:s:t:l:r:")) != -1)
    switch (opt)
      {
      case 'r': first_seed = strtoul (optarg, NULL, 0); break;
      case 'n': nthreads = atoi (optarg); break;
      case 'p': peak_mb = strtoul (optarg, NULL, 0); break;
      case 'w': working_mb = strtoul (optarg, NULL, 0); break;
      case 's': steady_s = strtod (optarg, NULL); break;
      case 't': trim_ms = atoi (optarg); break;
      case 'l': label = optarg; break;
      default:
	fprintf (stderr, "usage: %s [-r seed] [-n threads] [-p peak_mb] "
		 "[-w working_mb] [-s steady_s] [-t trim_ms] [-l label]\n",
		 argv[0]);
	return 2;
      }
  if (nthreads < 1 || nthreads > MAX_THREADS || working_mb == 0
      || working_mb > (SIZE_MAX >> 20) || peak_mb > (SIZE_MAX >> 20)
      || !isfinite (steady_s) || steady_s <= 0)
    return 2;

  if (pthread_barrier_init (&barrier, NULL, nthreads + 1) != 0)
    return 1;
  pthread_t t[MAX_THREADS], s, tr;
  for (long i = 0; i < nthreads; i++)
    if (pthread_create (&t[i], NULL, worker, (void *) i) != 0)
      {
	/* The barrier would wait for this thread forever.  */
	fprintf (stderr, "cannot create thread %ld\n", i);
	return 1;
      }
  if (pthread_create (&s, NULL, sampler, NULL) != 0
      || (trim_ms > 0 && pthread_create (&tr, NULL, trimmer, NULL) != 0))
    {
      fprintf (stderr, "cannot create a thread\n");
      return 1;
    }

  /* All threads have reached and left their peak.  */
  pthread_barrier_wait (&barrier);
  long start = now_ns ();
  struct rusage ru0;
  if (getrusage (RUSAGE_SELF, &ru0) != 0)
    {
      perror ("getrusage");
      return 1;
    }
  atomic_store (&in_steady, true);
  pthread_barrier_wait (&barrier);
  nanosleep (&(struct timespec) { (time_t) steady_s,
	(long) ((steady_s - (time_t) steady_s) * 1e9) }, NULL);
  atomic_store (&in_steady, false);
  atomic_store (&stop, true);
  pthread_barrier_wait (&barrier);
  double elapsed = (now_ns () - start) / 1e9;
  struct rusage ru1;
  if (getrusage (RUSAGE_SELF, &ru1) != 0)
    {
      perror ("getrusage");
      return 1;
    }
  unsigned long end_rss = read_rss ();
  pthread_barrier_wait (&barrier);

  for (int i = 0; i < nthreads; i++)
    pthread_join (t[i], NULL);
  pthread_join (s, NULL);
  if (trim_ms > 0)
    pthread_join (tr, NULL);

  unsigned long count = 0;
  long maxd = 0;
  static unsigned long merged[LAT_BUCKETS], merged_log[LAT_LOG_BUCKETS];
  for (int i = 0; i < nthreads; i++)
    {
      for (int b = 0; b < LAT_BUCKETS; b++)
	merged[b] += hist[i][b];
      for (int b = 0; b < LAT_LOG_BUCKETS; b++)
	merged_log[b] += hist_log[i][b];
      if (max_ns[i] > maxd)
	maxd = max_ns[i];
    }
  for (int b = 0; b < LAT_BUCKETS; b++)
    count += merged[b];
  for (int b = 0; b < LAT_LOG_BUCKETS; b++)
    count += merged_log[b];
  double q[2] = { 0.99, 0.999 }, res[2];
  for (int j = 0; j < 2; j++)
    {
      unsigned long want = (unsigned long) (q[j] * count), seen = 0;
      res[j] = maxd / 1000.0;
      int found = 0;
      for (int b = 0; b < LAT_BUCKETS && !found; b++)
	{
	  seen += merged[b];
	  if (seen > want)
	    {
	      res[j] = b * 10 / 1000.0;
	      found = 1;
	    }
	}
      for (int b = 0; b < LAT_LOG_BUCKETS && !found; b++)
	{
	  seen += merged_log[b];
	  if (seen > want)
	    {
	      res[j] = 1000.0 * (1L << b);
	      found = 1;
	    }
	}
    }

  unsigned long samples = atomic_load (&rss_samples);
  if (samples == 0 || count == 0)
    {
      fprintf (stderr, "no RSS or latency samples in the steady phase\n");
      return 1;
    }
  printf ("%s,%d,%.0f,%.1f,%.1f,%ld,%.2f,%.2f,%.1f,%lu,%.2f\n", label,
	  nthreads, atomic_load (&total_ops) / elapsed,
	  atomic_load (&rss_sum) / (double) samples / (1 << 20),
	  end_rss / (double) (1 << 20), ru1.ru_minflt - ru0.ru_minflt,
	  res[0], res[1], maxd / 1000.0, trims, trim_max_ns / 1e6);
  return fflush (stdout) != 0 || ferror (stdout);
}

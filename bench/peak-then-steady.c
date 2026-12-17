/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   A program that reaches a memory peak, frees most of it, and then
   keeps working with a smaller working set.  A few objects allocated
   during the peak stay alive, so the freed memory sits below the top
   of the heap and plain top trimming cannot return it.

   Each cycle has two phases:

     peak    allocate objects until PEAK_MB are in use, keep every
             PIN_EVERY-th object, free the others;
     steady  for STEADY_S seconds, repeatedly free a random object of
             a WORKING_MB working set and allocate a new one.

   A sampler thread reads the resident set size every 10 ms.  The
   program prints one line:

     label,total_s,steady_ops_per_s,steady_rss_mb,end_rss_mb,max_rss_mb,
       minflt,p99_us,p999_us,max_us

   where end_rss_mb is the mean over the cycles of the resident set size
   at the end of the steady phase and minflt the number of minor page
   faults of the whole run, and one line per cycle on standard error:

     cycle,label,cycle,peak_s,peak_minflt,steady_ops_per_s,steady_rss_mb,
       end_rss_mb,steady_minflt

   where peak_s is the time of the peak phase, steady_rss_mb the mean
   resident set size over the steady phase, end_rss_mb the resident set
   size at its end, and the minflt fields the number of minor page
   faults in each phase.  With -i, the <trim> lines that a glibc build with
   diagnostics adds to malloc_info are printed as well, at the start
   and at the end of each steady phase.

   With -t N, the main loop calls malloc_trim (0) every N ms, which is
   what a program can do today to get the same memory back.  With -o,
   it calls malloc_trim (0) once after each peak instead.

   The latency of every free and malloc pair of the steady phase is
   recorded, including the page faults of touching the new object and,
   with -t, the call of malloc_trim that the loop makes before the pair;
   p99_us and p999_us at the end of the line are its 99th and 99.9th
   percentiles in microseconds over all cycles, and max_us the longest
   pair.  Reading the clock around every pair slows every configuration
   alike.  */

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

static atomic_bool stop;
static atomic_bool in_steady;
static atomic_ulong steady_rss_sum;
static atomic_ulong steady_rss_samples;
static atomic_ulong max_rss;

/* Latency histogram: 10 ns buckets up to 1 ms, then one bucket per
   power of two of microseconds, up to about 70 s.  It is static, so
   that it neither calls malloc nor grows during the run.  */
#define LAT_BUCKETS 100000
#define LAT_LOG_BUCKETS 27
static unsigned long lat_hist[LAT_BUCKETS];
static unsigned long lat_log[LAT_LOG_BUCKETS];
static unsigned long lat_count;
static long lat_max;

static long
now_ns (void)
{
  struct timespec ts;
  clock_gettime (CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1000000000L + ts.tv_nsec;
}

static void
lat_add (long ns)
{
  long b = ns / 10;
  if (b < LAT_BUCKETS)
    lat_hist[b]++;
  else
    {
      /* Bucket I holds [2^I ms, 2^(I+1) ms).  */
      int i = 0;
      while (i < LAT_LOG_BUCKETS - 1 && ns >= (2000000L << i))
        i++;
      lat_log[i]++;
    }
  if (ns > lat_max)
    lat_max = ns;
  lat_count++;
}

/* Return the latency in microseconds below which a share Q of the
   samples falls.  */
static double
lat_quantile (double q)
{
  unsigned long want = (unsigned long) (q * lat_count), seen = 0;
  for (long b = 0; b < LAT_BUCKETS; b++)
    {
      seen += lat_hist[b];
      if (seen > want)
        return b * 10 / 1000.0;
    }
  for (int i = 0; i < LAT_LOG_BUCKETS; i++)
    {
      seen += lat_log[i];
      if (seen > want)
        return (1000.0 * (1L << i));
    }
  return lat_max / 1000.0;
}

static double
now (void)
{
  struct timespec ts;
  clock_gettime (CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* Return the resident set size in bytes, without calling malloc.  */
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

static void *
sampler (void *arg __attribute__ ((unused)))
{
  struct timespec period = { 0, 10 * 1000 * 1000 };

  while (!atomic_load (&stop))
    {
      unsigned long rss = read_rss ();
      if (rss > atomic_load (&max_rss))
        atomic_store (&max_rss, rss);
      if (atomic_load (&in_steady))
        {
          atomic_fetch_add (&steady_rss_sum, rss);
          atomic_fetch_add (&steady_rss_samples, 1);
        }
      nanosleep (&period, NULL);
    }
  return NULL;
}

/* Return a size between MIN_SIZE and MAX_SIZE, with small sizes more
   likely than large ones.  */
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

static long
minor_faults (void)
{
  struct rusage ru;
  if (getrusage (RUSAGE_SELF, &ru) != 0)
    {
      perror ("getrusage");
      exit (1);
    }
  return ru.ru_minflt;
}

/* Print the <trim> lines of the main arena in malloc_info.  */
static void
print_trim_info (const char *label, int cycle, const char *when)
{
  char *buf;
  size_t len;
  FILE *f = open_memstream (&buf, &len);
  if (f == NULL)
    return;
  malloc_info (0, f);
  fclose (f);

  char *save;
  for (char *line = strtok_r (buf, "\n", &save); line != NULL;
       line = strtok_r (NULL, "\n", &save))
    {
      if (strncmp (line, "</heap>", 7) == 0)
        break;
      if (strncmp (line, "<trim", 5) == 0)
        fprintf (stderr, "info,%s,%d,%s,%s\n", label, cycle, when, line);
    }
  free (buf);
}

static void *
xmalloc_touch (size_t size)
{
  char *p = malloc (size);
  if (p == NULL)
    {
      perror ("malloc");
      exit (1);
    }
  memset (p, 0x5a, size);
  return p;
}

int
main (int argc, char **argv)
{
  size_t peak_mb = 1024;
  size_t working_mb = 64;
  double steady_s = 5;
  int cycles = 3;
  int trim_ms = 0;
  unsigned int seed = 1;
  const char *label = "run";
  bool info = false;
  int opt;

  bool trim_once = false;
  while ((opt = getopt (argc, argv, "p:w:s:c:t:r:l:io")) != -1)
    switch (opt)
      {
      case 'i': info = true; break;
      case 'o': trim_once = true; break;
      case 'p': peak_mb = strtoul (optarg, NULL, 0); break;
      case 'w': working_mb = strtoul (optarg, NULL, 0); break;
      case 's': steady_s = strtod (optarg, NULL); break;
      case 'c': cycles = atoi (optarg); break;
      case 't': trim_ms = atoi (optarg); break;
      case 'r': seed = strtoul (optarg, NULL, 0); break;
      case 'l': label = optarg; break;
      default:
        fprintf (stderr, "usage: %s [-p peak_mb] [-w working_mb] "
                 "[-s steady_s] [-c cycles] [-t trim_ms] [-r seed] "
                 "[-l label] [-i] [-o]\n", argv[0]);
        return 2;
      }

  if (working_mb == 0 || working_mb > (SIZE_MAX >> 20)
      || peak_mb > (SIZE_MAX >> 20) || cycles <= 0
      || !isfinite (steady_s) || steady_s <= 0)
    return 2;
  size_t avg = (MIN_SIZE + MAX_SIZE) / 4;
  size_t npeak = (peak_mb << 20) / avg;
  size_t nwork = (working_mb << 20) / avg;
  void **peak = calloc (npeak, sizeof *peak);
  void **work = calloc (nwork, sizeof *work);
  void **pins = calloc (npeak / PIN_EVERY + 1, sizeof *pins);
  size_t npins = 0;
  if (peak == NULL || work == NULL || pins == NULL)
    return 1;

  pthread_t thr;
  if (pthread_create (&thr, NULL, sampler, NULL) != 0)
    {
      fprintf (stderr, "cannot create the sampler thread\n");
      return 1;
    }

  /* The peaks draw from streams of their own, seeded from the seed as
     given, since the steady phases use up SEED at the speed of the
     allocator.  */
  const unsigned int seed0 = seed;
  for (size_t i = 0; i < nwork; i++)
    work[i] = xmalloc_touch (random_size (&seed));

  double start = now ();
  double steady_time = 0;
  double end_rss_sum = 0;
  long faults_start = minor_faults ();
  unsigned long steady_ops = 0;

  for (int c = 0; c < cycles; c++)
    {
      /* Peak.  The objects pinned in the previous cycle are freed once
         the new peak is reached.  */
      double peak_start = now ();
      long peak_faults0 = minor_faults ();
      /* Each peak draws its sizes from its own stream, so that every
         configuration allocates the same peak in every cycle.  The
         steady phase runs for a fixed time, so a faster allocator draws
         more numbers from the steady stream there.  */
      unsigned int peak_seed = seed0 ^ (0x9e3779b9u * (unsigned int) (c + 1));
      for (size_t i = 0; i < npeak; i++)
        peak[i] = xmalloc_touch (random_size (&peak_seed));
      for (size_t i = 0; i < npins; i++)
        free (pins[i]);
      npins = 0;
      for (size_t i = 0; i < npeak; i++)
        if (i % PIN_EVERY == 0)
          pins[npins++] = peak[i];
        else
          free (peak[i]);
      if (trim_once)
        malloc_trim (0);
      double peak_time = now () - peak_start;
      long peak_faults = minor_faults () - peak_faults0;

      /* Steady.  */
      if (info)
        print_trim_info (label, c, "start");
      unsigned long rss_sum0 = atomic_load (&steady_rss_sum);
      unsigned long rss_samples0 = atomic_load (&steady_rss_samples);
      unsigned long ops0 = steady_ops;
      long faults0 = minor_faults ();
      atomic_store (&in_steady, true);
      double t0 = now ();
      double last_trim = t0;
      double t;
      while ((t = now ()) - t0 < steady_s)
        {
          bool trim = trim_ms > 0 && (t - last_trim) * 1000 >= trim_ms;
          for (int k = 0; k < 64; k++)
            {
              size_t i = rand_r (&seed) % nwork;
              long l0 = now_ns ();
              if (trim && k == 0)
                {
                  malloc_trim (0);
                  last_trim = t;
                }
              free (work[i]);
              work[i] = xmalloc_touch (random_size (&seed));
              lat_add (now_ns () - l0);
            }
          steady_ops += 64;
        }
      double cycle_time = now () - t0;
      steady_time += cycle_time;
      atomic_store (&in_steady, false);
      long faults = minor_faults () - faults0;
      unsigned long rss_end = read_rss ();
      end_rss_sum += rss_end;
      unsigned long samples = (atomic_load (&steady_rss_samples)
                               - rss_samples0);
      if (samples == 0)
        {
          fprintf (stderr, "no RSS samples in cycle %d\n", c);
          return 1;
        }
      double rss_mean = (double) (atomic_load (&steady_rss_sum)
                                  - rss_sum0) / samples;
      fprintf (stderr, "cycle,%s,%d,%.3f,%ld,%.0f,%.1f,%.1f,%ld\n", label,
               c, peak_time, peak_faults, (steady_ops - ops0) / cycle_time,
               rss_mean / (1 << 20), (double) rss_end / (1 << 20), faults);
      if (info)
        print_trim_info (label, c, "end");
    }

  double total = now () - start;
  atomic_store (&stop, true);
  pthread_join (thr, NULL);

  unsigned long samples = atomic_load (&steady_rss_samples);
  double steady_rss = (double) atomic_load (&steady_rss_sum) / samples;
  printf ("%s,%.3f,%.0f,%.1f,%.1f,%.1f,%ld,%.2f,%.2f,%.1f\n", label, total,
          steady_ops / steady_time, steady_rss / (1 << 20),
          end_rss_sum / cycles / (1 << 20),
          (double) atomic_load (&max_rss) / (1 << 20),
          minor_faults () - faults_start, lat_quantile (0.99),
          lat_quantile (0.999), lat_max / 1000.0);
  return fflush (stdout) != 0 || ferror (stdout);
}

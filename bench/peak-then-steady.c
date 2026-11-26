/* SPDX-License-Identifier: LGPL-2.1-or-later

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

     label,total_s,steady_ops_per_s,steady_rss_mb,max_rss_mb

   With -t N, the main loop calls malloc_trim (0) every N ms, which is
   what a program can do today to get the same memory back.  */

#define _GNU_SOURCE
#include <fcntl.h>
#include <malloc.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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
    return 0;
  ssize_t n = read (fd, buf, sizeof buf - 1);
  close (fd);
  if (n <= 0)
    return 0;
  buf[n] = '\0';

  unsigned long size, resident;
  if (sscanf (buf, "%lu %lu", &size, &resident) != 2)
    return 0;
  return resident * sysconf (_SC_PAGESIZE);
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
  int opt;

  while ((opt = getopt (argc, argv, "p:w:s:c:t:r:l:")) != -1)
    switch (opt)
      {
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
                 "[-l label]\n", argv[0]);
        return 2;
      }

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
  pthread_create (&thr, NULL, sampler, NULL);

  for (size_t i = 0; i < nwork; i++)
    work[i] = xmalloc_touch (random_size (&seed));

  double start = now ();
  double steady_time = 0;
  unsigned long steady_ops = 0;

  for (int c = 0; c < cycles; c++)
    {
      /* Peak.  The objects pinned in the previous cycle are freed once
         the new peak is reached.  */
      for (size_t i = 0; i < npeak; i++)
        peak[i] = xmalloc_touch (random_size (&seed));
      for (size_t i = 0; i < npins; i++)
        free (pins[i]);
      npins = 0;
      for (size_t i = 0; i < npeak; i++)
        if (i % PIN_EVERY == 0)
          pins[npins++] = peak[i];
        else
          free (peak[i]);

      /* Steady.  */
      atomic_store (&in_steady, true);
      double t0 = now ();
      double last_trim = t0;
      double t;
      while ((t = now ()) - t0 < steady_s)
        {
          for (int k = 0; k < 64; k++)
            {
              size_t i = rand_r (&seed) % nwork;
              free (work[i]);
              work[i] = xmalloc_touch (random_size (&seed));
            }
          steady_ops += 64;
          if (trim_ms > 0 && (t - last_trim) * 1000 >= trim_ms)
            {
              malloc_trim (0);
              last_trim = t;
            }
        }
      steady_time += now () - t0;
      atomic_store (&in_steady, false);
    }

  double total = now () - start;
  atomic_store (&stop, true);
  pthread_join (thr, NULL);

  unsigned long samples = atomic_load (&steady_rss_samples);
  double steady_rss = samples ? (double) atomic_load (&steady_rss_sum) / samples : 0;
  printf ("%s,%.3f,%.0f,%.1f,%.1f\n", label, total,
          steady_ops / steady_time, steady_rss / (1 << 20),
          (double) atomic_load (&max_rss) / (1 << 20));
  return 0;
}

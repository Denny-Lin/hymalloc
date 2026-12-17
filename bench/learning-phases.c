/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   Shows whether the release delay follows the program.

   The program frees a set of blocks, waits, and allocates them again,
   in three phases:

     fast   the blocks are allocated again after FAST_MS (default 20);
     slow   the blocks are allocated again after SLOW_MS (default 1500);
     fast   as the first phase.

   Releasing the blocks in the fast phases only causes page faults, so
   memory should be kept.  In the slow phase, releasing them soon after
   free saves memory for most of the wait at a small cost.

   While it waits, the program checks with mincore how many pages of
   the freed blocks are still resident, without looking at malloc
   internals.  The time from free until 90% of the pages are gone is
   the delay that malloc actually used.  A small block is freed and
   allocated again every 10 ms during the wait, so that free has a
   chance to release memory.

   With -t N, the program calls malloc_trim (0) every N ms instead, as
   a fixed policy to compare with.

   One CSV line is printed per cycle:

     label,phase,cycle,time_s,rss_before_reuse_mb,released_pct,
     release_ms,realloc_ms,resident_pct,free_ms

   release_ms is -1 if the blocks were not released before reuse, and
   released_pct and resident_pct are -1 if mincore could not look at any page.
   resident_pct is the mean share of the pages of the freed blocks that
   stayed resident during the wait, and free_ms the time spent in free
   and malloc_trim during the cycle, which includes the time to release
   pages.  */

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define BLOCK_SIZE (120 << 10)   /* Below the default mmap threshold.  */
#define NBLOCKS 256
#define TICK_SIZE (68 << 10)
#define POLL_MS 5
#define TICK_MS 10
#define MARGIN 256

static char *blocks[NBLOCKS];
static char *tick;
static size_t pagesize;

static double
now_ms (void)
{
  struct timespec ts;
  clock_gettime (CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static double
rss_mb (void)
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
  if (sscanf (buf, "%lu %lu", &size, &resident) != 2 || !resident)
    goto failed;
  return (double) resident * pagesize / (1 << 20);

failed:
  fprintf (stderr, "cannot measure RSS from /proc/self/statm\n");
  exit (1);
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

/* Return the share of resident pages, in percent, among the whole
   pages inside the freed blocks.  */
static double
resident_pct (void)
{
  unsigned char vec[BLOCK_SIZE / 4096 + 2];
  size_t resident = 0, total = 0;

  for (int i = 0; i < NBLOCKS; i++)
    {
      uintptr_t first = ((uintptr_t) blocks[i] + MARGIN + pagesize - 1)
                        & ~(pagesize - 1);
      uintptr_t end = ((uintptr_t) blocks[i] + BLOCK_SIZE - MARGIN)
                      & ~(pagesize - 1);
      if (end <= first)
        continue;
      size_t n = (end - first) / pagesize;
      if (mincore ((void *) first, end - first, vec) == 0)
        {
          for (size_t j = 0; j < n; j++)
            resident += vec[j] & 1;
          total += n;
          continue;
        }
      /* Part of the block may no longer be mapped, which an allocator
         does when it returns memory with munmap.  Look at each page: one
         that is not mapped (ENOMEM) is not resident; one that cannot be
         looked at for another reason is left out.  */
      for (size_t j = 0; j < n; j++)
        {
          unsigned char v;
          int r, tries = 0;
          while ((r = mincore ((void *) (first + j * pagesize), pagesize,
                               &v)) != 0
                 && errno == EAGAIN && ++tries < 3)
            ;
          if (r == 0)
            resident += v & 1;
          else if (errno != ENOMEM)
            continue;
          total++;
        }
    }
  /* -1 if no page could be looked at.  */
  return total ? 100.0 * resident / total : -1.0;
}

/* Time spent in free and malloc_trim in this cycle, in ms.  */
static double free_time;

static void
timed_free (void *p)
{
  double t = now_ms ();
  free (p);
  free_time += now_ms () - t;
}

static void
timed_trim (void)
{
  double t = now_ms ();
  malloc_trim (0);
  free_time += now_ms () - t;
}

static void
sleep_ms (double ms)
{
  struct timespec ts = { 0, (long) (ms * 1e6) };
  nanosleep (&ts, NULL);
}

int
main (int argc, char **argv)
{
  double fast_ms = 20, slow_ms = 1500, phase_s = 8;
  int trim_ms = 0;
  const char *label = "run";
  int opt;

  while ((opt = getopt (argc, argv, "f:s:d:t:l:")) != -1)
    switch (opt)
      {
      case 'f': fast_ms = atof (optarg); break;
      case 's': slow_ms = atof (optarg); break;
      case 'd': phase_s = atof (optarg); break;
      case 't': trim_ms = atoi (optarg); break;
      case 'l': label = optarg; break;
      default:
        fprintf (stderr, "usage: %s [-f fast_ms] [-s slow_ms] "
                 "[-d phase_s] [-t trim_ms] [-l label]\n", argv[0]);
        return 2;
      }

  if (!isfinite (phase_s) || phase_s <= 0
      || !isfinite (fast_ms) || fast_ms <= 0
      || !isfinite (slow_ms) || slow_ms <= 0 || trim_ms < 0)
    return 2;

  long ps = sysconf (_SC_PAGESIZE);
  if (ps <= 0)
    return 1;
  pagesize = ps;

  /* A small allocation after each block keeps the blocks from merging
     with each other or with the top of the heap.  */
  void *guards[NBLOCKS + 1];
  for (int i = 0; i < NBLOCKS; i++)
    {
      blocks[i] = xmalloc_touch (BLOCK_SIZE);
      guards[i] = xmalloc_touch (16);
    }
  tick = xmalloc_touch (TICK_SIZE);
  guards[NBLOCKS] = xmalloc_touch (16);

  const char *phases[] = { "fast1", "slow", "fast2" };
  double start = now_ms ();
  double last_trim = start;

  for (int ph = 0; ph < 3; ph++)
    {
      double gap = ph == 1 ? slow_ms : fast_ms;
      double phase_end = now_ms () + phase_s * 1e3;

      int cycle;
      for (cycle = 0; now_ms () < phase_end; cycle++)
        {
          free_time = 0;
          for (int i = 0; i < NBLOCKS; i++)
            timed_free (blocks[i]);
          double freed = now_ms ();
          double release_ms = -1, pct = 100, last_tick = freed;
          double pct_sum = 0;
          int samples = 0;

          /* Wait, giving free a chance to run, and watch the pages.  */
          for (double t = freed; t - freed < gap; t = now_ms ())
            {
              if (t - last_tick >= TICK_MS)
                {
                  timed_free (tick);
                  tick = xmalloc_touch (TICK_SIZE);
                  last_tick = t;
                }
              if (trim_ms > 0 && t - last_trim >= trim_ms)
                {
                  timed_trim ();
                  last_trim = t;
                }
              /* A sample in which no page could be looked at is left
                 out.  */
              double p = resident_pct ();
              if (p >= 0)
                {
                  pct = p;
                  pct_sum += p;
                  samples++;
                  if (release_ms < 0 && p <= 10)
                    release_ms = now_ms () - freed;
                }
              double left = gap - (now_ms () - freed);
              sleep_ms (left < POLL_MS ? (left > 0 ? left : 0) : POLL_MS);
            }

          double rss = rss_mb ();
          double t0 = now_ms ();
          for (int i = 0; i < NBLOCKS; i++)
            blocks[i] = xmalloc_touch (BLOCK_SIZE);
          double realloc_ms = now_ms () - t0;

          printf ("%s,%s,%d,%.3f,%.1f,%.1f,%.1f,%.2f,%.1f,%.3f\n", label,
                  phases[ph], cycle, (t0 - start) / 1e3, rss,
                  samples ? 100 - pct : -1,
                  release_ms, realloc_ms, samples ? pct_sum / samples : -1,
                  free_time);
        }
      if (cycle == 0)
        {
          fprintf (stderr, "no cycles in phase %s\n", phases[ph]);
          return 1;
        }
    }

  for (int i = 0; i < NBLOCKS; i++)
    free (blocks[i]);
  free (tick);
  for (int i = 0; i <= NBLOCKS; i++)
    free (guards[i]);
  return fflush (stdout) != 0 || ferror (stdout);
}

/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   Usage: release-extent BLOCK_COUNT full|front|joined
   Use a 64-bit Linux system with 4 KiB pages. Each time is in ns.
   step,index,elapsed,free,thread_cpu,resident_pages,gap,poll
   run,layout,count,pages,before,after_first,calls,first,max,sum,cpu,
       observed90,drained,refill,refill_minor_faults  */

/* Measure every triggering free until the same contiguous extent is gone.
   Use only the released library interface. No timer or syscall interposition. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <malloc.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { \
  fprintf (stderr, "line %d: %s (errno=%d)\n", __LINE__, #expr, errno); \
  exit (1); } } while (0)
enum { CHUNK = 96 * 1024, MAX = 5600, PS = 4096, LIMIT = 10000 };
static void *items[MAX];
static unsigned char bits[MAX * (CHUNK / PS + 1)];
static struct { long elapsed, cpu, duration, gap, poll; size_t resident; }
  samples[LIMIT];

static long
ns (clockid_t id)
{
  struct timespec t;
  CHECK (clock_gettime (id, &t) == 0);
  return t.tv_sec * 1000000000L + t.tv_nsec;
}

static uintptr_t
address (void *p)
{
  __asm__ volatile ("" : "+r" (p) :: "memory");
  return (uintptr_t) p;
}

static void *
take (size_t bytes)
{
  char *p = malloc (bytes);
  CHECK (p);
  memset (p, 1, bytes);
  __asm__ volatile ("" :: "r" (p) : "memory");
  return p;
}

static size_t
resident (uintptr_t first, uintptr_t last)
{
  size_t pages = (last - first) / PS;
  CHECK (first < last && pages <= sizeof bits);
  int r;
  do r = mincore ((void *) first, last - first, bits);
  while (r != 0 && errno == EAGAIN);
  CHECK (r == 0);
  size_t count = 0;
  for (size_t j = 0; j < pages; ++j)
    count += bits[j] & 1;
  return count;
}

/* Keep the trace even if the allocator stops making progress.  Avoid
   all output while measuring and before checking the refill.  */
static void
print_steps (int n)
{
  for (int i = 0; i < n; ++i)
    printf ("step,%d,%ld,%ld,%ld,%zu,%ld,%ld\n", i, samples[i].elapsed,
            samples[i].duration, samples[i].cpu, samples[i].resident,
            samples[i].gap, samples[i].poll);
}

int
main (int argc, char **argv)
{
  Dl_info a, b;
  CHECK (dladdr ((void *) malloc, &a) && dladdr ((void *) free, &b)
         && a.dli_fbase == b.dli_fbase);
  CHECK (argc == 3 && getpagesize () == PS && sizeof (void *) == 8);
  int count = atoi (argv[1]);
  CHECK (count > 0 && count <= MAX);
  const char *layout = argv[2];
  int joined = !strcmp (layout, "joined");
  int front = !strcmp (layout, "front");
  CHECK (joined || front || !strcmp (layout, "full"));
  size_t bytes = (size_t) count * (CHUNK + 16) - 16;
  if (joined)
    {
      for (int i = 0; i < count; ++i)
        {
          items[i] = take (CHUNK);
          if (i)
            CHECK (address (items[i]) == address (items[i-1]) + CHUNK + 16);
        }
    }
  else
    {
      /* Match the total size without creating live headers in the
         cold half.  Keep both single-block variants on the heap.  */
      CHECK (mallopt (M_MMAP_THRESHOLD, 1 << 30));
      items[0] = malloc (bytes);
      CHECK (items[0]);
      memset (items[0], 1, front ? bytes / 2 : bytes);
      __asm__ volatile ("" :: "r" (items[0]) : "memory");
    }
  char *guard = take (PS);
  void *trigger = take (CHUNK);
  char *tail = take (PS);
  uintptr_t base = address (items[0]), again = address (trigger);
  CHECK (address (guard) == base + bytes + 16);
  CHECK (address (tail) == again + CHUNK + 16);
  uintptr_t first = (base + 48 + PS - 1) & -(uintptr_t) PS;
  uintptr_t last = (base + bytes) & -(uintptr_t) PS;
  size_t pages = (last - first) / PS;
  for (int i = 0; i < (joined ? count : 1); ++i)
    free (items[i]);
  CHECK (usleep (2130000) == 0);
  size_t before = resident (first, last);
  if (front)
    {
      size_t filled = (base + bytes / 2 - first) / PS;
      CHECK (filled > 0 && before >= filled && before < pages);
      for (size_t j = 0; j < filled; ++j)
        CHECK (bits[j] & 1);
    }
  else
    CHECK (before == pages);

  /* Schedule the next free relative to the end of the previous free.
     Fit the residency check and the trigger allocation into that gap.
     Log the real gaps, including any missed deadlines.  */
  long start = ns (CLOCK_MONOTONIC), worst = 0, total = 0, cpu = 0;
  long elapsed = 0, gone90 = -1, previous = start;
  int n = 0;
  for (;;)
    {
      if (n >= LIMIT || elapsed >= 20000000000L)
        {
          fprintf (stderr, "incomplete after %d frees and %ld ns, "
                   "%zu of %zu pages still resident\n", n, elapsed,
                   samples[n - 1].resident, before);
          print_steps (n);
          return 1;
        }
      long c = ns (CLOCK_THREAD_CPUTIME_ID);
      long t = ns (CLOCK_MONOTONIC);
      free (trigger);
      long end = ns (CLOCK_MONOTONIC);
      long used = ns (CLOCK_THREAD_CPUTIME_ID) - c;
      long duration = end - t;
      elapsed = end - start;
      total += duration;
      cpu += used;
      if (duration > worst)
        worst = duration;
      long poll = ns (CLOCK_MONOTONIC);
      size_t left = resident (first, last);
      samples[n].poll = ns (CLOCK_MONOTONIC) - poll;
      samples[n].gap = t - previous;
      previous = end;
      samples[n].elapsed = elapsed;
      samples[n].cpu = used;
      samples[n].duration = duration;
      samples[n++].resident = left;
      if (10 * left <= before && gone90 < 0)
        gone90 = elapsed;
      if (!left)
        break;
      trigger = malloc (CHUNK);
      CHECK (trigger && address (trigger) == again);
      long due = end + 2000000L;
      struct timespec wake = { due / 1000000000L, due % 1000000000L };
      int status;
      do status = clock_nanosleep (CLOCK_MONOTONIC, TIMER_ABSTIME, &wake, NULL);
      while (status == EINTR);
      CHECK (status == 0);
    }

  struct rusage u, v;
  CHECK (getrusage (RUSAGE_THREAD, &u) == 0);
  long t = ns (CLOCK_MONOTONIC);
  void *reuse = take (bytes);
  long rewrite = ns (CLOCK_MONOTONIC) - t;
  CHECK (getrusage (RUSAGE_THREAD, &v) == 0);
  CHECK (address (reuse) == base && resident (first, last) == pages);
  for (int i = 0; i < PS; ++i)
    CHECK (((volatile char *) guard)[i] == 1 && ((volatile char *) tail)[i] == 1);

  printf ("allocator,%s,%s\n", a.dli_fname, b.dli_fname);
  print_steps (n);
  printf ("run,%s,%d,%zu,%zu,%zu,%d,%ld,%ld,%ld,%ld,%ld,%ld,%ld,%ld\n",
          layout, count, pages, before, samples[0].resident, n,
          samples[0].duration, worst, total, cpu, gone90, elapsed, rewrite,
          v.ru_minflt - u.ru_minflt);
  free (guard);
  free (tail);
  free (reuse);
  return fflush (stdout) != 0 || ferror (stdout);
}

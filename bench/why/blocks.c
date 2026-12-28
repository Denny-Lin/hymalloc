/* What blocks cost that are so large that each can have a mapping of its own,
   and how fast a program reads many of them together, which can depend on where
   they start: caches put equal parts of addresses into the same place.

   blocks LOAD BYTES COUNT TIMES
   fill    TIMES times: get COUNT blocks, write all of each, free them
   part    the same, but write only the first 100000 bytes of each
   quarter the same, but write only the first quarter of each
   grow    TIMES times: COUNT times make a block of BYTES a quarter larger and
	   write that, free it
   sum     get and write COUNT blocks; TIMES times: add up the first word of
	   each, then the second of each, and so on
   random  the same with words at random places, TIMES million in all
   triad   get and write COUNT blocks, in groups of three.  TIMES times,
	   add two arrays into the third, then move to the next group

   Prints the seconds of what is done TIMES times, peak resident KiB of this
   executable, minor faults of the process (including setup), and anonymous
   huge and total anonymous KiB the first time COUNT blocks are held.
   A negative number means the snapshot is unavailable.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#ifdef BLOCKS_COUNTERS
# include "block-counters.h"
#endif

static uint64_t *block[1024];
static volatile uint64_t result;

static double
now (void)
{
  struct timespec t;
  if (clock_gettime (CLOCK_MONOTONIC, &t) != 0)
    abort ();
  return t.tv_sec + t.tv_nsec / 1e9;
}

static void
get (size_t bytes, size_t written, int count)
{
  for (int i = 0; i < count; i++)
    {
      block[i] = malloc (bytes);
      if (block[i] == NULL)
	abort ();
      memset (block[i], i + 1, written);
    }
  /* The write matters even when the next operation is free.  */
  __asm__ volatile ("" ::: "memory");
}

/* Allow the compiler to use vector operations without an alias check.  */
static void
add (uint64_t *restrict a, const uint64_t *restrict b,
     const uint64_t *restrict c, size_t words)
{
  for (size_t w = 0; w < words; w++)
    a[w] = b[w] + c[w];
}

/* Avoid allocating stream buffers while looking at the heap.  */
static void
snapshot (const char *path, char *buf, size_t size)
{
  int fd = open (path, O_RDONLY);
  if (fd >= 0)
    {
      ssize_t n;
      while (size > 1 && (n = read (fd, buf, size - 1)) > 0)
	{
	  buf += n;
	  size -= n;
	}
      close (fd);
    }
  *buf = '\0';
}

static long
kb (const char *buf, const char *field)
{
  const char *p = strstr (buf, field);
  if (p == NULL)
    return -1;
  p += strlen (field);
  char *end;
  long value = strtol (p, &end, 10);
  return end != p && strncmp (end, " kB", 3) == 0 ? value : -1;
}

int
main (int argc, char **argv)
{
  if (argc != 5)
    return 2;
  size_t bytes = strtoull (argv[2], NULL, 10), words = bytes / 8;
  int count = atoi (argv[3]), times = atoi (argv[4]);
  int triad = strcmp (argv[1], "triad") == 0;
  if (count < 1 || count > 1024 || times < 1 || words == 0
      || (triad && count % 3 != 0)
      || (strcmp (argv[1], "part") == 0 && bytes < 100000))
    return 2;
  uint64_t sum = 0;
  char memory[4096] = "";
#ifdef BLOCKS_COUNTERS
  int counted = 0;
#endif
  double start = now ();
  if (strcmp (argv[1], "grow") == 0)
    for (int t = 0; t < times; t++)
      {
	size_t size = bytes;
	char *p = malloc (size);
	for (int i = 0; p != NULL && i < count; i++)
	  {
	    size_t more = size / 4;
	    if (size > SIZE_MAX - more)
	      return 2;
	    p = realloc (p, size + more);
	    if (p != NULL)
	      {
		memset (p + size, i + 1, more);
		__asm__ volatile ("" ::: "memory");
	      }
	    size += more;
	  }
	if (p == NULL)
	  abort ();
	free (p);
      }
  else if (strcmp (argv[1], "fill") == 0 || strcmp (argv[1], "part") == 0
	   || strcmp (argv[1], "quarter") == 0)
    for (int t = 0; t < times; t++)
      {
	get (bytes, argv[1][0] == 'p' ? 100000
	     : argv[1][0] == 'q' ? bytes / 4 : bytes, count);
	if (t == 0)
	  {
	    double before = now ();
	    snapshot ("/proc/self/smaps_rollup", memory, sizeof memory);
	    start += now () - before;
	  }
	for (int i = 0; i < count; i++)
	  free (block[i]);
      }
  else
    {
      get (bytes, bytes, count);
      snapshot ("/proc/self/smaps_rollup", memory, sizeof memory);
#ifdef BLOCKS_COUNTERS
      if (triad || strcmp (argv[1], "sum") == 0
          || strcmp (argv[1], "random") == 0)
        {
          block_counters_begin ();
          counted = 1;
        }
#endif
      start = now ();
      if (strcmp (argv[1], "sum") == 0)
	for (int t = 0; t < times; t++)
	  for (size_t w = 0; w < words; w++)
	    for (int i = 0; i < count; i++)
	      sum += block[i][w];
      else if (triad)
	for (int t = 0; t < times; t++)
	  {
	    for (int i = 0; i < count; i += 3)
	      add (block[i], block[i + 1], block[i + 2], words);
	    /* Force the stores on every pass, even when inputs repeat.  */
	    __asm__ volatile ("" ::: "memory");
	  }
      else if (strcmp (argv[1], "random") == 0)
	{
	  uint32_t x = 1;
	  for (long n = times * 1000000L / count; n > 0; n--)
	    {
	      x ^= x << 13, x ^= x >> 17, x ^= x << 5;
	      size_t w = (uint64_t) x * words >> 32;
	      for (int i = 0; i < count; i++)
		sum += block[i][w];
	    }
	}
      else
	return 2;
    }
  double seconds = now () - start;
#ifdef BLOCKS_COUNTERS
  if (counted)
    block_counters_end ();
#endif
  result = sum;
  struct rusage u;
  if (getrusage (RUSAGE_SELF, &u) != 0 || seconds <= 0)
    return 1;
  if (triad)
    for (int i = 0; i < count; i += 3)
      {
	uint64_t b = (unsigned char) (i + 2) * UINT64_C (0x0101010101010101);
	uint64_t c = (unsigned char) (i + 3) * UINT64_C (0x0101010101010101);
	for (size_t w = 0; w < words; w++)
	  if (block[i][w] != b + c)
	    return 1;
      }
  /* ru_maxrss can include the Python launcher before exec.  VmHWM
     belongs to the current address space.  */
  char status[4096];
  snapshot ("/proc/self/status", status, sizeof status);
  printf ("%.6f %ld %ld %ld %ld\n", seconds, kb (status, "\nVmHWM:"),
	  u.ru_minflt, kb (memory, "\nAnonHugePages:"), kb (memory, "\nAnonymous:"));
  return 0;
}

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

   Prints the seconds of what is done TIMES times, the KiB in memory at most,
   the page faults, and the KiB in huge pages while there are COUNT blocks, or a
   negative number if that was not looked at.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>

static uint64_t *block[1024];
static volatile uint64_t result;

static double
now (void)
{
  struct timespec t;
  clock_gettime (CLOCK_MONOTONIC, &t);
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
}

static long
huge_kb (void)
{
  long kb = -1;
  char line[256];
  FILE *f = fopen ("/proc/self/smaps_rollup", "r");
  while (f != NULL && fgets (line, sizeof line, f) != NULL)
    sscanf (line, "AnonHugePages: %ld", &kb);
  if (f != NULL)
    fclose (f);
  return kb;
}

int
main (int argc, char **argv)
{
  if (argc != 5)
    return 2;
  size_t bytes = strtoull (argv[2], NULL, 10), words = bytes / 8;
  int count = atoi (argv[3]), times = atoi (argv[4]);
  if (count < 1 || count > 1024)
    return 2;
  uint64_t sum = 0;
  long huge = -1;
  double start = now ();
  if (strcmp (argv[1], "grow") == 0)
    for (int t = 0; t < times; t++)
      {
	size_t size = bytes;
	char *p = malloc (size);
	for (int i = 0; p != NULL && i < count; i++)
	  {
	    size_t more = size / 4;
	    p = realloc (p, size + more);
	    if (p != NULL)
	      memset (p + size, i + 1, more);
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
	    huge = huge_kb ();
	    start += now () - before;
	  }
	for (int i = 0; i < count; i++)
	  free (block[i]);
      }
  else
    {
      get (bytes, bytes, count);
      huge = huge_kb ();
      start = now ();
      if (strcmp (argv[1], "sum") == 0)
	for (int t = 0; t < times; t++)
	  for (size_t w = 0; w < words; w++)
	    for (int i = 0; i < count; i++)
	      sum += block[i][w];
      else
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
    }
  double seconds = now () - start;
  result = sum;
  struct rusage u;
  getrusage (RUSAGE_SELF, &u);
  printf ("%.6f %ld %ld %ld\n", seconds, u.ru_maxrss, u.ru_minflt, huge);
  return 0;
}

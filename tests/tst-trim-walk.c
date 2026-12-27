/* Go on through a long bin where the last release scan stopped.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <stdbool.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>

/* Equal free blocks share one large bin.  Only madvise and the gaps
   between frees take time on the virtual clock, and a scan has time for
   a few blocks, so many scans are needed.  Each case starts in a new
   process.  */
enum { BLOCKS = 240, PAGE_NS = 500, FAULT_NS = 1000, GAP_NS = 2000000,
       FAILING = BLOCKS / 2, SCAN_NS = 1000000 };
enum scenario { ORDER, MERGE, FAIL_ONE };
static char *const cases[] = {
  [ORDER] = "order", [MERGE] = "merge", [FAIL_ONE] = "fail", NULL
};
static enum scenario scenario;
static volatile uint64_t now, delay_ns;
static volatile unsigned int reads;
static uintptr_t base;
static size_t ps, stride, size;
static char *block[BLOCKS], *guard[BLOCKS];
static volatile int calls, first_index, last_index, jumps, failures;
static volatile bool done[BLOCKS];

int
clock_gettime (clockid_t id, struct timespec *ts)
{
  if (!now || (id != CLOCK_MONOTONIC && id != CLOCK_MONOTONIC_COARSE))
    return syscall (SYS_clock_gettime, id, ts);
  /* The end of the measurement of the fault cost.  */
  if (id == CLOCK_MONOTONIC && reads && --reads == 0)
    now += delay_ns;
  ts->tv_sec = now / 1000000000;
  ts->tv_nsec = now % 1000000000;
  return 0;
}

int
madvise (void *addr, size_t bytes, int advice)
{
  uintptr_t p = (uintptr_t) addr;
  if (!now || advice != MADV_DONTNEED)
    return syscall (SYS_madvise, addr, bytes, advice);
  now += bytes / ps * PAGE_NS;
  if (p < base || p >= base + BLOCKS * stride)
    {
      reads = 2;
      delay_ns = bytes / ps * FAULT_NS;
      return syscall (SYS_madvise, addr, bytes, advice);
    }
  int i = (p - base) / stride;
  if (scenario == FAIL_ONE && i == FAILING)
    {
      /* Use up the time of any scan without making progress.  */
      ++failures;
      now += 2 * SCAN_NS;
      errno = EAGAIN;
      return -1;
    }
  if (calls++ == 0)
    first_index = i;
  if (last_index >= 0 && abs (i - last_index) > 1)
    ++jumps;
  last_index = i;
  /* A block goes back from its end, so a call that reaches its start is
     its last one.  A call can cover the end of one of two merged blocks
     and the start of the other.  */
  for (int j = i; j < BLOCKS && base + j * stride < p + bytes; ++j)
    if (p < base + j * stride + 2 * ps)
      done[j] = true;
  return syscall (SYS_madvise, addr, bytes, advice);
}

static int
count_done (void)
{
  int n = 0;
  for (int i = 0; i < BLOCKS; ++i)
    n += done[i];
  return n;
}

int
main (int argc, char **argv)
{
  rerun_with_tunables (argv, "glibc.malloc.trim_overhead=10");
  check_hymalloc ();
  if (argc == 1)
    {
      for (unsigned int i = 0; cases[i]; ++i)
	{
	  int status;
	  pid_t child = fork ();
	  CHECK (child >= 0);
	  if (child == 0)
	    {
	      char *args[] = { argv[0], cases[i], NULL };
	      execv ("/proc/self/exe", args);
	      FAIL ("execv: %s", strerror (errno));
	    }
	  CHECK (waitpid (child, &status, 0) == child);
	  if (status != 0)
	    FAIL ("case %s failed", cases[i]);
	}
      return 0;
    }
  CHECK (argc == 2);
  while (cases[scenario] && strcmp (argv[1], cases[scenario]))
    ++scenario;
  CHECK (cases[scenario] != NULL);
  ps = getpagesize ();
  CHECK (mallopt (M_MMAP_THRESHOLD, 1 << 30));
  CHECK (mallopt (M_TRIM_THRESHOLD, 1 << 30));
  size = 24 * ps;
  CHECK (size > 65536);
  for (int i = 0; i < BLOCKS; ++i)
    {
      block[i] = xmalloc (size);
      /* Too large for the per-thread cache.  */
      guard[i] = xmalloc (5000);
    }
  base = (uintptr_t) address_of (block[0]);
  stride = (uintptr_t) address_of (block[1]) - base;
  CHECK ((uintptr_t) address_of (block[BLOCKS - 1])
	 == base + (BLOCKS - 1) * stride);
  /* Larger than any of the blocks, so that none can serve it.  */
  size_t other = 40 * ps;
  char *pulse = xmalloc (other);
  char *tail = xmalloc (5000);
  uintptr_t again = (uintptr_t) address_of (pulse);
  for (int i = 0; i < BLOCKS; ++i)
    free (block[i]);
  struct timespec ts;
  CHECK (clock_gettime (CLOCK_MONOTONIC, &ts) == 0);
  now = (uint64_t) ts.tv_sec * 1000000000 + 1000000000;
  /* Sort the blocks into their bin, then let them become idle.  */
  free (pulse);
  pulse = xmalloc (other);
  CHECK ((uintptr_t) address_of (pulse) == again);
  now += 12000000000ULL;

  int scans = 0, merged = -1;
  last_index = -1;
  int wanted = BLOCKS - (scenario == FAIL_ONE);
  for (int i = 0; i < 4000 && count_done () < wanted; ++i)
    {
      calls = 0;
      free (pulse);
      if (calls != 0)
	++scans;
      pulse = xmalloc (other);
      CHECK ((uintptr_t) address_of (pulse) == again);
      now += GAP_NS;
      if (scenario == MERGE && merged < 0 && scans == 3)
	{
	  /* Merge the block at which the last scan stopped with the one
	     after it.  The new block belongs in another bin.  This free
	     scans as well and must go on right after the two.  */
	  merged = last_index + done[last_index];
	  CHECK (merged > 0 && merged + 2 < BLOCKS);
	  calls = 0;
	  free (guard[merged]);
	  CHECK (calls != 0 && first_index == merged + 2);
	}
    }
  CHECK (count_done () == wanted);
  if (scenario == ORDER)
    {
      /* With few scans there would be few places to go on from.  */
      CHECK (scans > 8);
      /* The first block and the end of the bin are out of order.  */
      CHECK (jumps <= 2);
    }
  if (scenario == MERGE)
    CHECK (merged >= 0);
  if (scenario == FAIL_ONE)
    CHECK (failures > 0);

  for (int i = 0; i < BLOCKS; ++i)
    if (i != merged)
      free (guard[i]);
  free (pulse);
  free (tail);
  return 0;
}

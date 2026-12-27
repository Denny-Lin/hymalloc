/* Combine adjacent release steps only after observing their cost.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <stdint.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>

/* The probe costs 10 us per fault, so an ordinary call is limited
   to 100 pages by the 1 ms scan target.  Returning populated pages
   costs much less here.  Use real kernel calls and a virtual clock.  */
enum { PAGES = 1024, FAULT_NS = 10000, PAGE_NS = 500, SCAN_NS = 1000000,
       PAUSE_NS = 850000, SINGLE = SCAN_NS / FAULT_NS };
static size_t ps;
static volatile uint64_t now, delay_ns;
static volatile unsigned int reads;
static volatile uintptr_t lo, hi, cursor, partial;
static volatile int phase, invalid, rejected;
static volatile unsigned int count, slowed;
static volatile size_t steps[PAGES];

int
clock_gettime (clockid_t id, struct timespec *ts)
{
  if (!now || (id != CLOCK_MONOTONIC && id != CLOCK_MONOTONIC_COARSE))
    return syscall (SYS_clock_gettime, id, ts);
  /* For a probe these are the start and end of the fault measurement.
     During a scan these are the end of a call and the next time check.  */
  if (id == CLOCK_MONOTONIC && reads && --reads == 0)
    now += delay_ns;
  ts->tv_sec = now / 1000000000;
  ts->tv_nsec = now % 1000000000;
  return 0;
}

int
madvise (void *addr, size_t bytes, int advice)
{
  if (!now || advice != MADV_DONTNEED)
    return syscall (SYS_madvise, addr, bytes, advice);

  uintptr_t first = (uintptr_t) addr, end = first + bytes;
  size_t n = bytes / ps;
  /* The last call in the transition test crosses into costly pages.  */
  if (phase == 4 && first < hi && end > lo)
    now += n * (count < 6 ? 1 : 6000);
  else
    now += n * PAGE_NS;
  if (!phase || first >= hi || end <= lo)
    {
      /* The first probe uses the large block.  The next can use
         the separate block that triggers the scan.  */
      reads = 2;
      delay_ns = n * FAULT_NS;
      return syscall (SYS_madvise, addr, bytes, advice);
    }

  if (!n || bytes % ps || first < lo || end != cursor || count == PAGES)
    {
      invalid = 1;
      errno = EINVAL;
      return -1;
    }
  steps[count++] = n;
  if (phase == 2 && count == 1)
    {
      /* Leave 100 us after the first 50 us step.  */
      reads = 2;
      delay_ns = PAUSE_NS;
    }
  if (phase <= 2 && n > SINGLE)
    {
      rejected = phase;
      /* Simulate both no progress and an error after releasing a
         prefix of the requested range.  The latter leaves a real
         hole below the suffix, as a locked page can do.  */
      if (phase == 2)
        {
          if (syscall (SYS_madvise, addr, ps, advice) != 0)
            invalid = 1;
          else
            partial = first;
        }
      errno = phase == 1 ? EAGAIN : EINVAL;
      return -1;
    }
  if (phase == 3 && n > SINGLE && !slowed)
    {
      /* Make this combined call more expensive than predicted.  */
      slowed = count;
      now += n * 3 * PAGE_NS;
    }
  int rc = syscall (SYS_madvise, addr, bytes, advice);
  if (rc == 0)
    {
      if (first <= partial && partial < end)
        partial = 0;
      cursor = first;
    }
  return rc;
}

static void
check_pages (void)
{
  unsigned char bits[PAGES];
  CHECK (!invalid && lo <= cursor && cursor <= hi);
  CHECK (hi > lo && hi - lo <= sizeof bits * ps);
  int r, attempts = 0;
  do
    r = mincore ((void *) lo, hi - lo, bits);
  while (r != 0 && errno == EAGAIN && ++attempts < 3);
  CHECK (r == 0);
  for (uintptr_t p = lo; p < hi; p += ps)
    CHECK ((bits[(p - lo) / ps] & 1) == (p < cursor && p != partial));
}

/* After six cheap steps, a slow one still fits but the next one
   would not.  Check that a later free can use a fresh allowance.  */
static void
check_transition (void *pulse, size_t size, uintptr_t again)
{
  phase = 4;
  now += 3000000000ULL;
  uint64_t start = now;
  errno = EDOM;
  free (pulse);
  CHECK (errno == EDOM);
  check_pages ();
  CHECK (count == 7);
  for (unsigned int i = 0; i < count; ++i)
    CHECK (steps[i] == SINGLE);
  CHECK (cursor == hi - 7 * SINGLE * ps && cursor > lo);
  CHECK (now - start >= SINGLE * (6 + 6000) && now - start < SCAN_NS);

  pulse = xmalloc (size);
  CHECK ((uintptr_t) pulse == again);
  count = 0;
  phase = 5;
  now += 100000000ULL;
  start = now;
  errno = EDOM;
  free (pulse);
  CHECK (errno == EDOM);
  check_pages ();
  CHECK (count && steps[0] == SINGLE);
  CHECK (now - start <= SCAN_NS && cursor == lo);
}

int
main (int argc, char **argv)
{
  const char *env = getenv ("GLIBC_TUNABLES");
  rerun_with_tunables (argv, env && strstr (env, "trim_overhead=1000")
                       ? "glibc.malloc.trim_overhead=50"
                       : "glibc.malloc.trim_overhead=10");
  check_hymalloc ();
  ps = getpagesize ();
  CHECK (mallopt (M_MMAP_THRESHOLD, 128 << 20));
  CHECK (mallopt (M_TRIM_THRESHOLD, 256 << 20));
  size_t bytes = PAGES * ps, size = 65536 + 3 * ps;
  char *block = xmalloc (bytes);
  char *guard = xmalloc (ps);
  void *pulse = xmalloc (size);
  char *tail = xmalloc (ps);
  uintptr_t base = (uintptr_t) address_of (block);
  uintptr_t again = (uintptr_t) address_of (pulse);
  CHECK ((uintptr_t) guard == base + bytes + 16);
  CHECK ((uintptr_t) tail == again + size + 16);
  memset (address_of (block), 1, bytes);
  memset (guard, 2, ps);
  memset (tail, 3, ps);
  lo = (base + 48 + ps - 1) & -ps;
  cursor = hi = (base + bytes) & -ps;
  struct timespec ts;
  CHECK (clock_gettime (CLOCK_MONOTONIC, &ts) == 0);
  now = ((uint64_t) ts.tv_sec + 1) * 1000000000;
  free (block);
  check_pages ();

  if (argc == 2)
    {
      CHECK (!strcmp (argv[1], "transition"));
      check_transition (pulse, size, again);
      goto done;
    }
  CHECK (argc == 1);

  /* Reject the enlarged interval.  The next scan must resume at
     the successful suffix, without a gap or an enlarged first call.  */
  phase = 1;
  now += 3000000000ULL;
  errno = EDOM;
  free (pulse);
  CHECK (errno == EDOM);
  check_pages ();
  CHECK (count >= 2 && steps[0] == SINGLE);
  if (!rejected)
    {
      /* The unmodified allocator must have made a complete pass in
         ordinary steps.  A missing scan is not a negative control.  */
      size_t remaining = (hi - lo) / ps;
      CHECK (cursor == lo && count == (remaining + SINGLE - 1) / SINGLE);
      for (unsigned int i = 0; i < count; ++i)
        {
          size_t n = remaining < SINGLE ? remaining : SINGLE;
          CHECK (steps[i] == n);
          remaining -= n;
        }
      CHECK (remaining == 0);
    }
  CHECK (rejected == 1);
  CHECK (steps[count - 1] > SINGLE);
  CHECK (lo < cursor && cursor < hi);
  size_t enlarged = steps[count - 1];
  CHECK (count == 2 && enlarged <= 2 * SINGLE);
  pulse = xmalloc (size);
  CHECK ((uintptr_t) pulse == again);

  /* Repeat after a pause under the lock.  Less of the next step
     should fit even though the cost estimate has improved.  */
  count = 0;
  phase = 2;
  now += 100000000;
  uint64_t start = now;
  errno = EDOM;
  free (pulse);
  CHECK (errno == EDOM);
  check_pages ();
  CHECK (rejected == 2 && count == 2 && steps[0] == SINGLE);
  CHECK (SINGLE < steps[1] && steps[1] < enlarged);
  /* Two ordinary calls matched the probe's cost.  The initial error
     has decayed twice, while the rejected call taught us nothing.
     Check the prediction as well as the cheaper actual elapsed time.  */
  size_t price = PAGE_NS + ((PAGE_NS * 3 / 4) * 3 / 4);
  size_t room = SCAN_NS - PAUSE_NS - SINGLE * PAGE_NS;
  CHECK (steps[1] == room / price);
  CHECK (partial == cursor - steps[1] * ps && partial > lo);
  CHECK (now - start <= SCAN_NS);
  size_t left = (cursor - lo) / ps;
  pulse = xmalloc (size);
  CHECK ((uintptr_t) pulse == again);

  /* Allow time to pay for the simulated pause.  The step immediately
     after the expensive call must go back to its ordinary size.  */
  count = 0;
  phase = 3;
  now += 500000000;
  start = now;
  free (pulse);
  check_pages ();
  CHECK (steps[0] == SINGLE && slowed == 2 && slowed < count);
  /* Better predictions leave room for more than in the first scan.
     Always doubling the size would fail this check.  */
  CHECK (steps[1] > enlarged);
  CHECK (steps[slowed] == SINGLE);
  for (unsigned int i = 0; i < count; ++i)
    CHECK (steps[i] <= 2 * SINGLE);
  CHECK (cursor == lo && !partial && now - start <= SCAN_NS);
  CHECK (count < (left + SINGLE - 1) / SINGLE);

done:
  phase = 0;
  for (size_t i = 0; i < ps; ++i)
    {
      CHECK (((volatile char *) guard)[i] == 2);
      CHECK (((volatile char *) tail)[i] == 3);
    }
  free (guard);
  free (tail);

  /* Start with the original estimates for the change in page cost.  */
  if (argc == 1)
    {
      char *const args[] = { argv[0], "transition", NULL };
      execv ("/proc/self/exe", args);
      FAIL ("execv: %s", strerror (errno));
    }
  return 0;
}

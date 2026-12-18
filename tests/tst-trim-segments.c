/* Release a large free chunk in steps and adapt to changes in page cost.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <stdint.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>

enum { PAGES = 1024 };
static size_t ps;
static volatile uint64_t now, page_cost;
static volatile uintptr_t low, high, cursor;
static volatile uintptr_t blocked_page;
static volatile int blocked_attempts;
static volatile int watching, invalid, fail_once, fail_after_release, fail_clock;
static volatile size_t largest;

/* Keep real kernel calls except for the simulated clock and injected
   failures.  Do not allocate in either hook.  */
int
clock_gettime (clockid_t id, struct timespec *ts)
{
  if (!now || (id != CLOCK_MONOTONIC && id != CLOCK_MONOTONIC_COARSE))
    return syscall (SYS_clock_gettime, id, ts);
  if (fail_clock && id == CLOCK_MONOTONIC)
    {
      fail_clock = 0;
      errno = EIO;
      return -1;
    }
  now += 100;
  ts->tv_sec = now / 1000000000;
  ts->tv_nsec = now % 1000000000;
  return 0;
}

int
madvise (void *addr, size_t length, int advice)
{
  if (!now || advice != MADV_DONTNEED)
    return syscall (SYS_madvise, addr, length, advice);
  size_t pages = length / ps;
  now += pages * page_cost;
  uintptr_t start = (uintptr_t) addr, end = start + length;
  if (blocked_page && start <= blocked_page && blocked_page < end)
    {
      ++blocked_attempts;
      errno = EINVAL;
      return -1;
    }
  int target = watching && end > low && start < high;
  if (target)
    {
      if (start < low || end != cursor || !pages || length % ps)
        invalid = 1;
      if (fail_once)
        {
          fail_once = 0;
          errno = EAGAIN;
          return -1;
        }
    }
  int ret = syscall (SYS_madvise, addr, length, advice);
  if (target && ret == 0)
    {
      cursor = start;
      if (fail_after_release)
        {
          fail_clock = 1;
          fail_after_release = 0;
        }
      if (pages > largest)
        largest = pages;
    }
  return ret;
}

static unsigned char bits[PAGES];

/* Check every page independently of the addresses passed to madvise.
   In particular, checking the first and last pages misses gaps left
   after a failed release.  */
static size_t
resident_pages (void)
{
  CHECK (high > low && (high - low) / ps <= PAGES);
  size_t n = (high - low) / ps, count = 0;
  int r, attempts = 0;
  do
    r = mincore ((void *) low, high - low, bits);
  while (r != 0 && errno == EAGAIN && ++attempts < 3);
  CHECK (r == 0);
  for (size_t i = 0; i < n; ++i)
    count += bits[i] & 1;
  return count;
}

static void
check_pages (void)
{
  CHECK (!invalid && low <= cursor && cursor <= high);
  CHECK (resident_pages () == (cursor - low) / ps);
  for (uintptr_t p = low; p < high; p += ps)
    CHECK ((bits[(p - low) / ps] & 1) == (p < cursor));
}

static void *pulse;
static size_t pulse_size;

/* Reallocate the exact block we freed.  This gives the scanner a
   chance to run without increasing the number of other free chunks.  */
static void
trigger_after (uint64_t gap_ns)
{
  uintptr_t expected = (uintptr_t) address_of (pulse);
  now += gap_ns;
  errno = EDOM;
  free (pulse);
  CHECK (errno == EDOM);
  pulse = xmalloc (pulse_size);
  CHECK ((uintptr_t) pulse == expected);
}

static void
trigger_scan (void)
{
  trigger_after (10000000);
}

static void
step (void)
{
  trigger_scan ();
  check_pages ();
}

/* Teach the arena a low release cost on blocks that were barely
   touched.  Leave the block fully released.  */
static void
train_cheap (uintptr_t base, size_t bytes)
{
  page_cost = 1;
  for (int i = 0; i < 24; ++i)
    {
      void *block = xmalloc (bytes);
      CHECK ((uintptr_t) block == base);
      free (block);
      cursor = high;
      watching = 1;
      step ();
      CHECK (cursor == low);
      watching = 0;
    }
  page_cost = 4000;
}

/* Reuse the front of a fully released block and merge it back.
   Its untouched suffix must stay out of subsequent calls.  */
static void
rewrite_front (uintptr_t base, size_t pages)
{
  void *prefix = xmalloc (pages * ps);
  CHECK ((uintptr_t) prefix == base);
  memset (address_of (prefix), 9, pages * ps);
  /* The new remainder starts at the end of the page-multiple request.  */
  cursor = (base + pages * ps + 64 + ps - 1) & -ps;
  CHECK (low < cursor && cursor < high);
  watching = 1;
  free (prefix);
  check_pages ();
  uintptr_t saved = cursor;
  step ();
  CHECK (cursor < saved);
  if (pages * page_cost > 1000000)
    CHECK (cursor > low);
  for (int i = 0; i < 64 && cursor != low; ++i)
    step ();
  CHECK (cursor == low);
  watching = 0;
}

int
main (int argc, char **argv)
{
  (void) argc;
  const char *env = getenv ("GLIBC_TUNABLES");
  rerun_with_tunables (argv, env && strstr (env, "trim_overhead=1000")
                       ? "glibc.malloc.trim_overhead=50"
                       : "glibc.malloc.trim_overhead=10");
  check_hymalloc ();
  ps = getpagesize ();
  CHECK (mallopt (M_MMAP_THRESHOLD, 128 << 20));
  CHECK (mallopt (M_TRIM_THRESHOLD, 256 << 20));
  const size_t bytes = PAGES * ps;
  char *block = xmalloc (bytes);
  char *guard = xmalloc (ps);
  pulse_size = 3 * ps + 65536;
  pulse = xmalloc (pulse_size);
  char *tail = xmalloc (ps);
  memset (address_of (block), 1, bytes);
  memset (guard, 2, ps);
  memset (tail, 3, ps);

  /* On the supported 64-bit ABIs the 64-byte free record area starts
     16 bytes before the user pointer.  A page-multiple request has a
     chunk ending exactly at the end of the requested range.  */
  uintptr_t base = (uintptr_t) address_of (block);
  CHECK ((uintptr_t) guard == base + bytes + 16);
  CHECK ((uintptr_t) tail == (uintptr_t) pulse + pulse_size + 16);
  low = (base + 48 + ps - 1) & -ps;
  cursor = high = (base + bytes) & -ps;
  struct timespec ts;
  CHECK (clock_gettime (CLOCK_MONOTONIC, &ts) == 0);
  now = ((uint64_t) ts.tv_sec + 1) * 1000000000;
  page_cost = 4000;
  free (block);
  check_pages ();

  now += 3000000000ULL;
  watching = 1;
  step ();
  if (cursor == low)
    FAIL ("the first scan returned the entire populated block");
  CHECK (low < cursor && cursor < high);
  size_t fast = largest;
  uintptr_t saved = cursor;
  fail_once = 1;
  step ();
  CHECK (!fail_once && cursor == saved);

  /* Both a split and in-place growth must preserve the released suffix
     without returning any of the caller's live pages.  */
  char *prefix = xmalloc (64 * ps);
  CHECK ((uintptr_t) prefix == base);
  memset (prefix, 4, 64 * ps);
  /* The remainder starts at base + grown.  Put its progress word
     exactly on its first releasable page.  The last step can discard
     that word, but must not bring the page back to record success.  */
  low = (base + 128 * ps + 64 + ps - 1) & -ps;
  size_t grown = low - base - 64;
  CHECK (grown >= 128 * ps && grown % 16 == 0);
  prefix = realloc (prefix, grown);
  CHECK ((uintptr_t) prefix == base);
  memset (prefix + 64 * ps, 5, grown - 64 * ps);
  CHECK (cursor == saved && cursor > low);
  check_pages ();

  /* The time of the failed attempt counts towards the search wait.
     Both budgets may skip several pulses before trying again.  The
     first slow call may overshoot.  Later calls must shrink.  */
  page_cost *= 10;
  for (int i = 0; i < 64 && cursor == saved; ++i)
    step ();
  CHECK (low < cursor && cursor < saved);
  saved = cursor;
  largest = 0;
  for (int i = 0; i < 4; ++i)
    step ();
  CHECK (cursor < saved && largest > 0 && largest < fast);

  page_cost /= 10;
  for (int i = 0; i < 64 && cursor != low; ++i)
    step ();
  CHECK (cursor == low);
  step ();
  watching = 0;
  for (size_t i = 0; i < grown; ++i)
    CHECK (((volatile char *) prefix)[i] == (i < 64 * ps ? 4 : 5));
  free (prefix);

  /* Freeing the front back into a partially released chunk keeps the
     high end unchanged.  An explicit trim can finish in one call.  */
  block = xmalloc (bytes);
  CHECK ((uintptr_t) block == base);
  memset (address_of (block), 6, bytes);
  free (block);
  low = (base + 48 + ps - 1) & -ps;
  cursor = high;
  check_pages ();
  watching = 1;
  step ();
  CHECK (low < cursor && cursor < high);
  saved = cursor;
  prefix = xmalloc (64 * ps);
  CHECK ((uintptr_t) prefix == base);
  free (prefix);
  step ();
  CHECK (low < cursor && cursor < saved);
  watching = 0;
  CHECK (malloc_trim (0) == 1);
  cursor = low;
  check_pages ();

  /* Old progress must not let a newly populated prefix or a full
     block be returned in a single call that overruns the budget.  */
  train_cheap (base, bytes);
  rewrite_front (base, 384);
  train_cheap (base, bytes);
  block = xmalloc (bytes);
  CHECK ((uintptr_t) block == base);
  memset (address_of (block), 7, bytes);
  free (block);
  cursor = high;
  check_pages ();
  watching = 1;
  step ();
  CHECK (low < cursor && cursor < high);

  /* The kernel returned the pages even if the following timestamp
     was unavailable.  The next step must resume below those pages.  */
  saved = cursor;
  fail_after_release = 1;
  step ();
  CHECK (!fail_clock && !fail_after_release && low < cursor && cursor < saved);
  for (int i = 0; i < 64 && cursor != low; ++i)
    step ();
  CHECK (cursor == low);
  watching = 0;

  /* A persistent EINVAL at the high end must not pin the entire
     prefix.  Once the error is gone, the skipped range must be tried
     again even though the scan has already reached the low end.  */
  block = xmalloc (bytes);
  CHECK ((uintptr_t) block == base);
  memset (address_of (block), 8, bytes);
  blocked_page = high - ps;
  free (block);
  size_t n = (high - low) / ps;
  for (int i = 0; i < 64; ++i)
    {
      trigger_scan ();
      resident_pages ();
      if (!(bits[n / 4] & 1))
        break;
    }
  CHECK (blocked_attempts > 0 && !(bits[n / 4] & 1) && (bits[n - 1] & 1));
  blocked_page = 0;
  for (int i = 0; i < 64 && resident_pages () != 0; ++i)
    trigger_scan ();
  check_pages ();

  /* Explicit trim in a debug build writes to all pages first.  If
     the call then fails, an older record must not prevent automatic
     release of those pages.  A normal build leaves them alone.  */
  CHECK (malloc_trim (0) == 1);
  check_pages ();
  int previous = blocked_attempts;
  blocked_page = high - ps;
  CHECK (malloc_trim (0) == 1);
  CHECK (blocked_attempts == previous + 1);
  blocked_page = 0;
  if (getenv ("HYMALLOC_TEST_DEBUG_FILL"))
    CHECK (resident_pages () == n);
  for (int i = 0; i < 64 && resident_pages () != 0; ++i)
    trigger_scan ();
  check_pages ();

  rewrite_front (base, 64);

  /* Dense frees can share one scan.  Start the first step at a tick
     boundary so that the second free can run within that same tick.  */
  block = xmalloc (bytes);
  CHECK ((uintptr_t) block == base);
  memset (address_of (block), 10, bytes);
  cursor = high;
  free (block);
  watching = 1;
  for (int i = 0; i < 64 && cursor == high; ++i)
    {
      trigger_after (1000000 - now % 1000000);
      check_pages ();
    }
  CHECK (low < cursor && cursor < high);
  saved = cursor;
  uint64_t tick = now / 1000000;
  trigger_after (0);
  check_pages ();
  CHECK (now / 1000000 == tick && low < cursor && cursor < saved);

  /* With a page costing three quarters of a millisecond, a second
     page cannot fit in the same scan.  After two single-page steps
     even an estimate starting at zero exceeds the remaining quarter.
     A new scan must still be able to make progress.  */
  page_cost = 750000;
  int singles = 0;
  for (int i = 0; i < 64 && singles < 2; ++i)
    {
      saved = cursor;
      trigger_after (1000000 - now % 1000000);
      check_pages ();
      if (cursor < saved)
        singles = saved - cursor == ps ? singles + 1 : 0;
    }
  CHECK (singles == 2 && cursor > low);
  tick = now / 1000000;
  saved = cursor;
  trigger_after (0);
  check_pages ();
  CHECK (now / 1000000 == tick && cursor == saved);
  page_cost = 4000;
  for (int i = 0; i < 64 && cursor != low; ++i)
    step ();
  CHECK (cursor == low);
  watching = 0;

  /* The same block fits in one scan when calls are far apart.  Keep
     its size and cost fixed, then bring the calls closer together.
     A two-millisecond gap used to allow a whole scan on every free.  */
  page_cost = 500;
  for (int round = 0; round < 4; ++round)
    {
      block = xmalloc (bytes);
      CHECK ((uintptr_t) block == base);
      memset (address_of (block), 12, bytes);
      cursor = high;
      free (block);
      check_pages ();
      watching = 1;
      for (int i = 0; i < 64 && cursor == high; ++i)
        {
          trigger_after (round == 3 ? 2000000 : 50000000);
          check_pages ();
        }
      CHECK (cursor < high);
      if (round == 2)
        CHECK (cursor == low);
      if (round == 3)
        CHECK (cursor > low);
      for (int i = 0; i < 64 && cursor != low; ++i)
        step ();
      CHECK (cursor == low);
      watching = 0;
    }

  /* Leave the next chunk header exactly at a page boundary.  Its page
     is already resident.  Repeatedly taking half of it must not read
     the clock to charge a new fault.  */
  uintptr_t boundary = (base + 3 * ps - 1) & -ps;
  size_t pad = boundary - base;
  char *head = xmalloc (pad);
  CHECK ((uintptr_t) head == base);
  memset (head, 11, pad);
  low = cursor = boundary + ps;
  check_pages ();
  for (int i = 0; i < 4; ++i)
    {
      uint64_t before = now;
      void *piece = xmalloc (ps / 2);
      CHECK ((uintptr_t) piece == boundary + 16 && now == before);
      free (piece);
      check_pages ();
    }

  /* The request still fits in the first page, but the record of the
     remainder crosses into the next one.  Charge that page exactly
     when it first becomes resident.  */
  uint64_t before = now;
  void *edge = xmalloc (ps - 48);
  CHECK ((uintptr_t) edge == boundary + 16 && now > before);
  cursor = low + ps;
  check_pages ();
  /* The next allocation straddles the same page boundary.  Its
     header already brought that page back, so do not charge it twice.  */
  before = now;
  void *overlap = xmalloc (ps / 2);
  CHECK ((uintptr_t) overlap == low - 16 && now == before);
  check_pages ();
  free (overlap);
  for (size_t i = 0; i < pad; ++i)
    CHECK (((volatile char *) head)[i] == 11);
  free (edge);
  free (head);

  for (size_t i = 0; i < ps; ++i)
    {
      CHECK (((volatile char *) guard)[i] == 2);
      CHECK (((volatile char *) tail)[i] == 3);
    }
  free (pulse);
  free (guard);
  free (tail);
  return 0;
}

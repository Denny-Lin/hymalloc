/* A failed release stays pending, and does not stop other free chunks.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>

enum { BLOCKS = 3, PULSES = 64, BLOCK_SIZE = 8 << 20,
       PULSE_SIZE = 128 << 10, SPACER_SIZE = 4 << 20,
       GUARD_SIZE = 96 << 10, HOLE_SIZE = 64 << 10 };
static size_t ps;
static _Atomic uint64_t now;
static _Atomic int inject, watching;
static _Atomic unsigned int failed;
static _Atomic unsigned int released[BLOCKS], retried[BLOCKS];
static _Atomic uintptr_t partial_page;
static uintptr_t starts[BLOCKS], ends[BLOCKS];

struct fixture
{
  void *pulse[PULSES], *spacer, *guard[BLOCKS], *hole_guard;
  char *block[BLOCKS];
  size_t pulses;
};

int
clock_gettime (clockid_t id, struct timespec *ts)
{
  uint64_t t = atomic_load_explicit (&now, memory_order_relaxed);
  if (t == 0 || (id != CLOCK_MONOTONIC && id != CLOCK_MONOTONIC_COARSE
                 && id != CLOCK_THREAD_CPUTIME_ID))
    return syscall (SYS_clock_gettime, id, ts);
  ts->tv_sec = t / 1000000000;
  ts->tv_nsec = t % 1000000000;
  return 0;
}

int
madvise (void *addr, size_t bytes, int advice)
{
  uintptr_t first = (uintptr_t) addr, last = first + bytes;
  if (advice != MADV_DONTNEED
      || !atomic_load_explicit (&watching, memory_order_acquire))
    return syscall (SYS_madvise, addr, bytes, advice);

  /* Charge both clocks, so every attempt has a nonzero modeled cost,
     including probes of a low hole outside the injected ranges.  */
  atomic_fetch_add_explicit (&now, bytes / ps * 1000, memory_order_relaxed);
  int tracked = 0;
  for (int i = 0; i < BLOCKS; i++)
    tracked |= first < ends[i] && last > starts[i];
  if (!tracked)
    return syscall (SYS_madvise, addr, bytes, advice);

  int mode = atomic_load_explicit (&inject, memory_order_relaxed);
  if (mode == 0)
    for (int i = 0; i < BLOCKS; i++)
      if (first < ends[i] && last > starts[i])
        atomic_fetch_add_explicit (&retried[i], 1, memory_order_relaxed);
  if (mode != 0)
    {
      if (mode == 2)
        {
          CHECK (bytes >= ps);
          CHECK (syscall (SYS_madvise, addr, ps, advice) == 0);
          uintptr_t empty = 0;
          atomic_compare_exchange_strong (&partial_page, &empty, first);
        }
      atomic_fetch_add_explicit (&failed, 1, memory_order_relaxed);
      errno = EAGAIN;
      return -1;
    }
  int r = syscall (SYS_madvise, addr, bytes, advice);
  if (r != 0)
    atomic_fetch_add_explicit (&failed, 1, memory_order_relaxed);
  else
    for (int i = 0; i < BLOCKS; i++)
      if (first < ends[i] && last > starts[i])
        atomic_fetch_add_explicit (&released[i], 1, memory_order_relaxed);
  return r;
}

static void
advance (void)
{
  /* More than the use history and every scheduled cooldown.  */
  atomic_fetch_add_explicit (&now, 120000000000ULL, memory_order_relaxed);
}

static size_t
resident (uintptr_t first, uintptr_t last)
{
  unsigned char bits[8192];
  CHECK (first < last && (last - first) / ps <= sizeof bits);
  int r;
  unsigned int attempts = 0;
  do
    r = mincore ((void *) first, last - first, bits);
  while (r != 0 && errno == EAGAIN && ++attempts < 3);
  CHECK (r == 0);
  size_t n = 0;
  for (size_t i = 0; i < (last - first) / ps; i++)
    n += bits[i] & 1;
  return n;
}

static size_t
left (int i)
{
  return resident (starts[i], ends[i]);
}

static void
setup (struct fixture *f, size_t pulses, int hole)
{
  void *low = NULL;
  if (hole)
    {
      /* Below the pulse, but too small to satisfy its next allocation.
         This stays dirty below the working boundary until the pass ends.  */
      low = xmalloc (HOLE_SIZE);
      memset (low, 0x39, HOLE_SIZE);
      f->hole_guard = xmalloc (GUARD_SIZE);
      memset (f->hole_guard, 0x5a, GUARD_SIZE);
    }
  f->pulses = pulses;
  for (size_t i = 0; i < pulses; i++)
    f->pulse[i] = xmalloc (PULSE_SIZE);
  f->spacer = xmalloc (SPACER_SIZE);
  memset (f->spacer, 0x5a, SPACER_SIZE);
  for (int i = 0; i < BLOCKS; i++)
    {
      f->block[i] = xmalloc (BLOCK_SIZE);
      memset (f->block[i], 0x39, BLOCK_SIZE);
      f->guard[i] = xmalloc (GUARD_SIZE);
      memset (f->guard[i], 0x5a, GUARD_SIZE);
      starts[i] = ((uintptr_t) address_of (f->block[i]) + 128 + ps - 1) & -ps;
      ends[i] = ((uintptr_t) address_of (f->block[i]) + BLOCK_SIZE) & -ps;
      CHECK (resident (starts[i], ends[i]) == (ends[i] - starts[i]) / ps);
    }
  /* The pulse must be below the chunks under test: its use must not keep
     the high address boundary above those chunks.  Guards stay live.  */
  CHECK ((uintptr_t) f->pulse[pulses - 1] < starts[0]);
  CHECK (ends[0] < starts[1] && ends[1] < starts[2]);
  struct timespec ts;
  CHECK (syscall (SYS_clock_gettime, CLOCK_MONOTONIC, &ts) == 0);
  atomic_store (&now, (uint64_t) ts.tv_sec * 1000000000 + ts.tv_nsec
                      + 1000000000);
  atomic_store_explicit (&watching, 1, memory_order_release);
  if (low != NULL)
    free (low);
}

static void
free_blocks (struct fixture *f)
{
  for (int i = 0; i < BLOCKS; i++)
    free (f->block[i]);
}

static void
pulse (struct fixture *f)
{
  advance ();
  uintptr_t before = (uintptr_t) address_of (f->pulse[0]);
  free (f->pulse[0]);
  f->pulse[0] = xmalloc (PULSE_SIZE);
  CHECK ((uintptr_t) f->pulse[0] == before);
}

static void
check_live (struct fixture *f)
{
  CHECK (*(unsigned char *) f->spacer == 0x5a);
  CHECK (((unsigned char *) f->spacer)[SPACER_SIZE - 1] == 0x5a);
  for (int i = 0; i < BLOCKS; i++)
    {
      CHECK (*(unsigned char *) f->guard[i] == 0x5a);
      CHECK (((unsigned char *) f->guard[i])[GUARD_SIZE - 1] == 0x5a);
    }
  if (f->hole_guard != NULL)
    {
      CHECK (*(unsigned char *) f->hole_guard == 0x5a);
      CHECK (((unsigned char *) f->hole_guard)[GUARD_SIZE - 1] == 0x5a);
    }
}

static void
finish (struct fixture *f)
{
  check_live (f);
  atomic_store (&watching, 0);
  for (size_t i = 0; i < f->pulses; i++)
    free (f->pulse[i]);
  for (int i = 0; i < BLOCKS; i++)
    free (f->guard[i]);
  free (f->spacer);
  free (f->hole_guard);
}

static void *
owner (void *arg)
{
  struct fixture *f = arg;
  setup (f, PULSES, 0);
  free_blocks (f);
  return NULL;
}

static void
run_case (const char *name)
{
  struct fixture f = { 0 };
  if (strcmp (name, "thread") == 0)
    {
      atomic_store (&inject, 1);
      pthread_t th;
      CHECK (pthread_create (&th, NULL, owner, &f) == 0);
      CHECK (pthread_join (th, NULL) == 0);
      CHECK (atomic_load (&failed) >= BLOCKS);
      atomic_store (&inject, 0);
      /* These allocations belong to the ended arena.  Freeing them
         drives that arena without assuming that a new thread takes it.  */
      for (size_t i = 0; i < f.pulses; i++)
        {
          advance ();
          free (f.pulse[i]);
        }
      f.pulses = 0;
    }
  else
    {
      int partial = strcmp (name, "partial") == 0;
      int locked = strcmp (name, "mlock") == 0;
      int hole = strcmp (name, "wrap") == 0;
      CHECK (partial || locked || hole || strcmp (name, "failure") == 0);
      setup (&f, 1, hole);
      uintptr_t page = (starts[BLOCKS - 1] + ends[BLOCKS - 1]) / 2 & -ps;
      if (locked && mlock ((void *) page, ps) != 0)
        UNSUPPORTED ("mlock: %s", strerror (errno));
      atomic_store (&inject, locked ? 0 : (partial ? 2 : 1));
      free_blocks (&f);
      if (partial)
        {
          for (int i = 0; i < PULSES && atomic_load (&partial_page) == 0; i++)
            pulse (&f);
          uintptr_t p = atomic_load (&partial_page);
          CHECK (p != 0);
          if (resident (p, p + ps) != 0)
            FAIL ("failed probe touched discarded page");
        }
      else
        for (int i = 0; i < PULSES; i++)
          pulse (&f);
      CHECK (atomic_load (&failed) != 0);
      if (locked)
        {
          /* A failing high chunk must not starve the lower chunks.  */
          CHECK (left (0) == 0 && left (1) == 0);
          CHECK (resident (page, page + ps) == 1);
          CHECK (munlock ((void *) page, ps) == 0);
        }
      atomic_store (&inject, 0);
      for (int i = 0; i < 2 * PULSES; i++)
        pulse (&f);
    }
  for (int i = 0; i < BLOCKS; i++)
    {
      size_t n = left (i);
      if (n != 0)
        FAIL ("failed range was not retried: block %d has %zu resident pages; "
              "%u attempts after injection, %u successful releases",
              i, n, atomic_load (&retried[i]), atomic_load (&released[i]));
    }
  finish (&f);
}

int
main (int argc, char **argv)
{
  if (argc == 1)
    {
      const char *cases[] = { "failure", "partial", "mlock", "thread", "wrap" };
      const char *budgets[] = { "10", "50" };
      for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++)
        for (size_t j = 0; j < sizeof budgets / sizeof budgets[0]; j++)
          {
            pid_t pid = fork ();
            CHECK (pid >= 0);
            if (pid == 0)
              {
                unsetenv ("HYMALLOC_TEST_RERUN");
                execl ("/proc/self/exe", argv[0], cases[i], budgets[j], NULL);
                _exit (1);
              }
            int status;
            CHECK (waitpid (pid, &status, 0) == pid && WIFEXITED (status));
            if (WEXITSTATUS (status) == 77)
              printf ("unsupported: %s at budget %s\n", cases[i], budgets[j]);
            else
              CHECK (WEXITSTATUS (status) == 0);
          }
      return 0;
    }
  CHECK (argc == 3 && (strcmp (argv[2], "10") == 0
                      || strcmp (argv[2], "50") == 0));
  char tunables[256];
  snprintf (tunables, sizeof tunables,
            "glibc.malloc.trim_overhead=%s:glibc.malloc.tcache_count=0:"
            "glibc.malloc.mmap_threshold=1073741824:"
            "glibc.malloc.trim_threshold=1073741824:"
            "glibc.malloc.arena_max=2:glibc.malloc.hugetlb=0", argv[2]);
  rerun_with_tunables (argv, tunables);
  check_hymalloc ();
  CHECK (prctl (PR_SET_THP_DISABLE, 1, 0, 0, 0) == 0);
  ps = getpagesize ();
  CHECK (ps >= 1024 && (ps & (ps - 1)) == 0);
  run_case (argv[1]);
  return 0;
}

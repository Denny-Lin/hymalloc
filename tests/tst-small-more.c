/* More checks for the blocks of up to 64 KiB.  Each one runs in a process of
   its own: tst-small-more runs all, tst-small-more NAME only one.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#undef _FORTIFY_SOURCE
#include "test.h"
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/param.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <sys/wait.h>
#include <time.h>

/* As in small.c: SMALL_META_BYTES and 1 << SMALL_LEAF_SHIFT.  */
#ifndef META
# define META (512 << 10)
#endif
#ifndef LEAF
# define LEAF (1UL << 31)
#endif

enum { SMALL = 65536 };

/* What the library calls.  Needs --export-dynamic.  */
static volatile bool no_meta, slow_meta, stop_clock, one_part;
static volatile int metas, clocks, protects;
static volatile bool hold_meta, holding;

void *
mmap (void *a, size_t n, int prot, int flags, int fd, off_t offset)
{
  if (n == META)
    {
      __atomic_add_fetch (&metas, 1, __ATOMIC_RELAXED);
      if (slow_meta)
	usleep (2000);
      if (hold_meta)
	{
	  holding = true;
	  usleep (300000);
	}
      if (no_meta)
	{
	  errno = ENOMEM;
	  return MAP_FAILED;
	}
    }
  return (void *) syscall (SYS_mmap, a, n, prot, flags, fd, offset);
}

int
mprotect (void *a, size_t n, int prot)
{
  __atomic_add_fetch (&protects, 1, __ATOMIC_RELAXED);
  return syscall (SYS_mprotect, a, n, prot);
}

int
clock_gettime (clockid_t id, struct timespec *t)
{
  __atomic_add_fetch (&clocks, 1, __ATOMIC_RELAXED);
  int result = syscall (SYS_clock_gettime, id, t);
  if (stop_clock)
    *t = (struct timespec) { 1000000, 0 };
  return result;
}

/* With this, all threads share one part, also on a machine with many CPUs.  */
int
get_nprocs (void)
{
  if (slow_meta)
    usleep (2000);
  return one_part ? 1 : sysconf (_SC_NPROCESSORS_ONLN);
}

static size_t
resident (void)
{
  size_t pages = 0;
  FILE *f = fopen ("/proc/self/statm", "r");
  CHECK (f != NULL && fscanf (f, "%*u %zu", &pages) == 1);
  fclose (f);
  return pages * getpagesize ();
}

/* The bytes of the N at P that are resident.  Counts no other memory, of which
   an emulator can need much.  */
static size_t
present (void *p, size_t n)
{
  const size_t ps = getpagesize ();
  size_t bytes = 0;
  for (uintptr_t a = (uintptr_t) p / ps * ps; a < (uintptr_t) p + n; a += ps)
    {
      unsigned char in;
      if (mincore ((void *) a, 1, &in) == 0 && (in & 1) != 0)
	bytes += ps;
    }
  return bytes;
}

static void
no_huge_pages (void)
{
  CHECK (prctl (PR_SET_THP_DISABLE, 1, 0, 0, 0) == 0);
}

/* The system gives no more memory than it has.  */
static bool
strict_overcommit (void)
{
  int mode = 0;
  FILE *f = fopen ("/proc/sys/vm/overcommit_memory", "r");
  if (f != NULL)
    {
      CHECK (fscanf (f, "%d", &mode) == 1);
      fclose (f);
    }
  return mode == 2;
}

static unsigned char
mark (void *p)
{
  return ((uintptr_t) p >> 4) * 31 + 1;
}

static void
filled (void *p, size_t n)
{
  unsigned char *b = p;
  for (size_t i = 0; i < n; i++)
    if (b[i] != mark (p))
      FAIL ("%p[%zu] is %#x instead of %#x", p, i, b[i], mark (p));
}

/* A bin keeps no full pack as long as nobody has needed blocks again.  Each
   block that is freed here is from another slab, which it keeps from being
   free.  */
static void
test_keep (void)
{
  enum { SLABS = 1100, PER_SLAB = 63, N = SLABS * PER_SLAB };
  static void *p[N];
  no_huge_pages ();
  for (int i = 0; i < N; i++)
    p[i] = xmalloc (1024);
  for (int j = 0; j < PER_SLAB; j++)
    for (int i = j; i < N; i += PER_SLAB)
      free (p[i]);
  size_t blocks = mallinfo2 ().ordblks;
  /* 2 packs of the thread, each with 64 blocks, and what it puts back at
     once.  */
  if (blocks > (2 * 64 + 30) * PER_SLAB)
    FAIL ("%zu free blocks are in slabs", blocks);
}

/* Threads that need the same leaf of the table for the first time.  Getting
   memory for it takes long.  */
static pthread_barrier_t barrier;

static void *
first_block (void *arg)
{
  pthread_barrier_wait (&barrier);
  void *p = xmalloc (16);
  pthread_barrier_wait (&barrier);
  if (malloc_usable_size (p) != 16)
    FAIL ("a slab is not in the table");
  free (p);
  return arg;
}

static void
test_first_leaf (void)
{
  for (int i = 0; i < 20; i++)
    {
      pid_t pid = fork ();
      CHECK (pid >= 0);
      if (pid == 0)
	{
	  enum { N = 8 };
	  pthread_t t[N];
	  alarm (60);
	  CHECK (pthread_barrier_init (&barrier, NULL, N) == 0);
	  slow_meta = true;
	  for (int j = 0; j < N; j++)
	    CHECK (pthread_create (&t[j], NULL, first_block, NULL) == 0);
	  for (int j = 0; j < N; j++)
	    CHECK (pthread_join (t[j], NULL) == 0);
	  _exit (0);
	}
      int status;
      CHECK (waitpid (pid, &status, 0) == pid && status == 0);
    }
}

/* A slab across the border of two parts of the table, when there is no memory
   for the second.  What was entered for its start has to be removed, and its
   memory is used for other blocks.  */
static void
test_border_no_meta (void)
{
  enum { HOLE = 300 * 15, CLOSE = 8, END = 500 };
  enum { MOST = LEAF / SMALL + HOLE };
  static void *p[MOST], *q[END];
  no_huge_pages ();
  /* Slabs of 1 MiB that do not start at a multiple of that.  */
  uintptr_t slab = (uintptr_t) xmalloc (SMALL) >> 16 << 16;
  if (slab % (1 << 20) == 0)
    CHECK (xmalloc (1024) != NULL);
  int n = 0;
  do
    {
      CHECK (n < MOST);
      p[n] = malloc (SMALL);
      if (p[n] == NULL && strict_overcommit ())
	UNSUPPORTED ("needs up to 2 GiB");
      CHECK (p[n] != NULL);
    }
  while (n++ < HOLE || (uintptr_t) p[n - 1] % LEAF < LEAF - (CLOSE << 20)
	 || (uintptr_t) p[n - 1] % LEAF > LEAF - (CLOSE / 2 << 20));
  /* Their descriptions are used again.  */
  for (int i = 0; i < HOLE; i++)
    free (p[i]);
  malloc_trim (0);
  /* There have to be more of them than places before the border.  */
  for (int i = 0; i < 100000; i++)
    CHECK (xmalloc (1000) != NULL);
  no_meta = true;
  size_t tiny = 0;
  while (malloc_usable_size (xmalloc (16)) == 16)
    CHECK (tiny++ < 10000000);
  /* Up to the border, and then from malloc.c.  */
  int last = 0;
  size_t before = mallinfo2 ().arena;
  for (int i = 0; last < END; i++)
    {
      void *b = xmalloc (SMALL);
      if (malloc_usable_size (b) == SMALL)
	CHECK (i < MOST);
      if (last > 0 || malloc_usable_size (b) != SMALL)
	q[last++] = memset (b, mark (b), SMALL);
    }
  size_t after = mallinfo2 ().arena;
  if (after > before + 2 * (size_t) END * SMALL)
    FAIL ("the heap grew from %zu to %zu", before, after);
  int across = 0;
  for (int i = 0; i < END; i++)
    {
      across += (uintptr_t) q[i] / LEAF != (uintptr_t) q[0] / LEAF;
      filled (q[i], SMALL);
      free (q[i]);
    }
  malloc_trim (0);
  if (across == 0)
    UNSUPPORTED ("no block is beyond the border");
}

/* With several free chunks of about the same size, the first one that has a
   place for a slab is not the smallest.  Matters with trim_overhead=0.  */
static void
test_find_place (void)
{
  enum { N = 64 };
  char *no[N], *yes[N], *good = NULL;
  for (int i = 0; i < N; i++)
    {
      no[i] = xmalloc (66000);
      CHECK (xmalloc (SMALL + 1000) != NULL);
      yes[i] = xmalloc (97000);
      CHECK (xmalloc (SMALL + 1000) != NULL);
    }
  int left = 0;
  for (int i = 0; i < N; i++)
    {
      size_t skip = -((uintptr_t) no[i] - 16) % 65536;
      if (skip > 1000 && left < 8)
	{
	  free (no[i]);
	  left++;
	}
      skip = -((uintptr_t) yes[i] - 16) % 65536;
      if (skip >= 32 && skip < 30000 && good == NULL)
	free (good = yes[i]);
    }
  CHECK (left == 8 && good != NULL);
  /* This sorts them into their bin.  */
  CHECK (xmalloc (120000) != NULL);
  /* No slab has blocks of this size yet.  */
  char *p = xmalloc (1500);
  CHECK (malloc_usable_size (p) == 1536);
  if (p < good || p >= good + 97000)
    FAIL ("the place for a slab at %p was not found: %p", good, p);
}

/* If a thread cannot get another heap, its slabs come from the main arena.  */
static void *
other_arena (void *arg)
{
  enum { N = (80 << 20) / SMALL };
  static void *p[N];
  int slabs = 0;
  size_t pages = 0;
  free (xmalloc (100000));
  FILE *f = fopen ("/proc/self/statm", "r");
  CHECK (f != NULL && fscanf (f, "%zu", &pages) == 1);
  fclose (f);
  struct rlimit limit;
  limit.rlim_cur = limit.rlim_max = pages * getpagesize () + (50 << 20);
  CHECK (setrlimit (RLIMIT_AS, &limit) == 0);
  for (int i = 0; i < N; i++)
    slabs += malloc_usable_size (p[i] = xmalloc (SMALL)) == SMALL;
  for (int i = 0; i < N; i++)
    free (p[i]);
  if (slabs < N * 9 / 10)
    FAIL ("only %d of %d blocks are from slabs", slabs, N);
  return arg;
}

static void
test_other_arena (void)
{
  pthread_t t;
  if (arena_max () == 1)
    UNSUPPORTED ("needs 2 arenas");
  no_huge_pages ();
  CHECK (pthread_create (&t, NULL, other_arena, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
}

/* malloc_trim gives back the free pages at the end of a slab too.  */
static void
test_trim_end (void)
{
  enum { PER_SLAB = 15, N = 100 * PER_SLAB };
  static char *p[N];
  no_huge_pages ();
  for (int i = 0; i < N; i++)
    memset (p[i] = xmalloc (SMALL), 1, SMALL);
  size_t full = resident ();
  for (int i = 0; i < N; i++)
    if ((uintptr_t) p[i] % (1 << 20) != (uintptr_t) p[0] % (1 << 20))
      free (p[i]);
  malloc_trim (0);
  size_t after = resident ();
  if (after > full / 4)
    FAIL ("%zu bytes are resident before and %zu after", full, after);
}

/* tcache_count=0 turns the cache of the threads off.  A block of malloc.c has
   room for 8 bytes more than its size in steps of 16.  */
static void
test_no_cache (void)
{
  CHECK (setenv ("GLIBC_TUNABLES", "glibc.malloc.tcache_count=0", 1) == 0);
  execl ("/proc/self/exe", "tst-small-more", "no_cache_again", NULL);
  FAIL ("cannot run the test again");
}

static void
test_no_cache_again (void)
{
  void *p = xmalloc (16);
  CHECK (malloc_usable_size (p) == 24);
  free (p);
}

/* While the clock does not go on, it is read ever less often.  */
static void
test_clock (void)
{
  enum { N = 1000, ROUNDS = 2000 };
  static void *p[N];
  stop_clock = true;
  for (int round = 0; round < ROUNDS; round++)
    {
      if (round == 100)
	clocks = 0;
      for (int i = 0; i < N; i++)
	p[i] = xmalloc (1000);
      for (int i = 0; i < N; i++)
	free (p[i]);
    }
  if (clocks > ROUNDS)
    FAIL ("the clock was read %d times", clocks);
}

/* malloc_trim gives back what is free outside of slabs too, if it has found
   free pages in one.  */
static void
test_trim_both (void)
{
  enum { N = 500, LARGE = 100000, SLABS = 8, PER_SLAB = 15 };
  static char *p[N], *q[SLABS * PER_SLAB];
  no_huge_pages ();
  for (int i = 0; i < SLABS * PER_SLAB; i++)
    memset (q[i] = xmalloc (SMALL), 1, SMALL);
  for (int i = 0; i < N; i++)
    memset (p[i] = xmalloc (LARGE), 1, LARGE);
  CHECK (xmalloc (LARGE) != NULL);
  size_t full = resident ();
  for (int i = 0; i < SLABS * PER_SLAB; i++)
    if (i % 2 == 0)
      free (q[i]);
  for (int i = 0; i < N; i++)
    free (p[i]);
  CHECK (malloc_trim (0) == 1);
  size_t after = resident ();
  if (after + (size_t) N * LARGE * 3 / 4 > full)
    FAIL ("%zu bytes are resident before and %zu after", full, after);
}

/* A slab becomes free only when malloc_trim gives a pack from another part
   back to it.  */
enum { MIXED = 20, EACH = 60 };
static void *theirs[MIXED][EACH];
static const size_t mixed[MIXED]
  = { 4608, 5120, 5632, 6144, 6656, 7168, 7680, 8192, 9216, 10240, 11264, 12288,
      13312, 14336, 15360, 16384, 20480, 32768, 45056, 65536 };

static void *
allocate_mixed (void *arg)
{
  pthread_barrier_wait (&barrier);
  for (int s = 0; s < MIXED; s++)
    for (int i = 0; i < EACH; i++)
      memset (theirs[s][i] = xmalloc (mixed[s]), 1, mixed[s]);
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  return arg;
}

static void
test_trim_parts (void)
{
  static void *mine[MIXED][EACH];
  const char *budget = getenv ("GLIBC_TUNABLES");
  pthread_t t;
  no_huge_pages ();
  CHECK (pthread_barrier_init (&barrier, NULL, 2) == 0);
  free (xmalloc (16));
  CHECK (pthread_create (&t, NULL, allocate_mixed, NULL) == 0);
  for (int s = 0; s < MIXED; s++)
    for (int i = 0; i < EACH; i++)
      memset (mine[s][i] = xmalloc (mixed[s]), 1, mixed[s]);
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  for (int s = 0; s < MIXED; s++)
    for (int i = 0; i < EACH; i++)
      {
	free (theirs[s][i]);
	free (mine[s][i]);
      }
  malloc_trim (0);
  size_t all = 0, left = 0;
  for (int s = 0; s < MIXED; s++)
    for (int i = 0; i < EACH; i++)
      {
	all += 2 * mixed[s];
	left += present (theirs[s][i], mixed[s]) + present (mine[s][i], mixed[s]);
      }
  /* The other thread still has a few blocks, and what is in the same pages
     stays too, which is more with larger pages.  */
  if (getpagesize () > 16384)
    printf ("the pages are too large to compare\n");
  /* With hugetlb, less than a huge page at the end of the heap stays.  */
  else if (left > (all / (getpagesize () > 4096 ? 8 : 32)
		   + (budget != NULL && strstr (budget, "hugetlb") != NULL
		      ? 2 << 20 : 0)))
    FAIL ("%zu of %zu bytes that were freed are resident", left, all);
  pthread_barrier_wait (&barrier);
  CHECK (pthread_join (t, NULL) == 0);
}

/* The statistics add up, and count no used block as free.  */
static void
test_sums (void)
{
  enum { N = 585 * 20 };
  static void *p[N];
  free (xmalloc (100));
  malloc_trim (0);
  struct mallinfo2 before = mallinfo2 ();
  for (int i = 0; i < N; i++)
    p[i] = xmalloc (100);
  struct mallinfo2 full = mallinfo2 ();
  if (full.ordblks > before.ordblks + 585)
    FAIL ("%zu free blocks before and %zu after", before.ordblks, full.ordblks);
  CHECK (full.uordblks + full.fordblks == full.arena);
  /* No slab becomes free.  */
  for (int i = 0; i < N; i += 2)
    free (p[i]);
  full = mallinfo2 ();
  CHECK (full.ordblks > before.ordblks + N / 4);
  CHECK (full.uordblks + full.fordblks == full.arena);

  /* What malloc_stats writes is the same.  */
  char name[] = "/tmp/tst-small-more-XXXXXX", line[200];
  int fd = mkstemp (name), old = dup (STDERR_FILENO);
  CHECK (fd >= 0 && old >= 0 && unlink (name) == 0);
  setvbuf (stderr, NULL, _IONBF, 0);
  CHECK (dup2 (fd, STDERR_FILENO) == STDERR_FILENO);
  malloc_stats ();
  CHECK (dup2 (old, STDERR_FILENO) == STDERR_FILENO);
  FILE *f = fdopen (fd, "r");
  CHECK (f != NULL);
  rewind (f);
  unsigned int used = 0;
  while (fgets (line, sizeof line, f) != NULL)
    sscanf (line, "in use bytes     = %u", &used);
  full = mallinfo2 ();
  size_t now = full.uordblks + full.hblkhd;
  if (used > now + 65536 || now > used + 65536)
    FAIL ("malloc_stats: %u bytes in use, mallinfo2: %zu", used, now);
}

/* realloc: a block that cannot get smaller stays, and size 0 frees it.  What is
   after a block is not read.  */
static void
test_realloc_more (void)
{
  void *p = xmalloc (16);
  uintptr_t was = (uintptr_t) p;
  p = realloc (p, 3);
  CHECK ((uintptr_t) p == was);
  p = realloc (p, 16);
  CHECK ((uintptr_t) p == was);
  free (p);
  malloc_trim (0);
  size_t before = mallinfo2 ().uordblks;
  for (int i = 0; i < 10000; i++)
    CHECK (realloc (xmalloc (1000), 0) == NULL);
  size_t after = mallinfo2 ().uordblks;
  if (after > before + 1000000)
    FAIL ("realloc to 0: %zu bytes in use before and %zu after", before, after);
  /* More than there is after it in the heap.  */
  p = xmalloc (1000);
  size_t large = mallinfo2 ().arena + (256 << 20);
  CHECK ((p = realloc (p, large)) != NULL);
  free (p);
}

/* The statistics of blocks with a mapping of their own, after realloc.  */
static void
test_mapped (void)
{
  struct mallinfo2 before = mallinfo2 ();
  char *p = xmalloc (64 << 20);
  for (int i = 1; i <= 1000; i++)
    CHECK ((p = realloc (p, (64 << 20) + (i % 7) * 100000)) != NULL);
  struct mallinfo2 full = mallinfo2 ();
  CHECK (full.hblks == before.hblks + 1);
  CHECK (full.hblkhd >= before.hblkhd + malloc_usable_size (p));
  CHECK (full.hblkhd <= before.hblkhd + malloc_usable_size (p) + 65536);
  free (p);
  struct mallinfo2 after = mallinfo2 ();
  if (after.hblkhd != before.hblkhd)
    FAIL ("%zu bytes are mapped before and %zu after", before.hblkhd,
	  after.hblkhd);
}

/* The descriptions of slabs are used again, also if there is no memory for the
   slab.  */
static void
test_descriptions (void)
{
  enum { N = 8000 };
  static void *p[N];
  int before = 0;
  for (int round = 0; round < 30; round++)
    {
      for (int i = 0; i < N; i++)
	p[i] = xmalloc (SMALL);
      for (int i = 0; i < N; i++)
	free (p[i]);
      if (round == 0)
	before = metas;
    }
  if (metas > before + 1)
    FAIL ("%d maps for descriptions after one round, %d after 30", before,
	  metas);

  struct rlimit limit = { 1 << 20, 1 << 20 };
  CHECK (setrlimit (RLIMIT_AS, &limit) == 0);
  while (malloc (SMALL) != NULL)
    ;
  before = metas;
  for (int i = 0; i < 20000; i++)
    CHECK (malloc (SMALL) == NULL);
  if (metas > before + 1)
    FAIL ("%d maps for descriptions before malloc fails, %d after", before,
	  metas);
}

/* Blocks that a bin had kept and that are used again count as used.  */
static void
test_used (void)
{
  enum { N = 20000 };
  static void *p[N];
  for (size_t size = 16; size <= SMALL; size *= 4)
    for (int round = 0; round < 3; round++)
      {
	size_t live = 0;
	const int n = size <= 16384 ? N : N / 4;
	for (int i = 0; i < n; i++)
	  {
	    p[i] = xmalloc (size);
	    live += malloc_usable_size (p[i]);
	  }
	size_t used = mallinfo2 ().uordblks;
	if (used < live)
	  FAIL ("%zu bytes are in use, but only %zu count", live, used);
	for (int i = 0; i < n; i++)
	  free (p[i]);
      }
}

/* A free chunk as large as a slab that starts a few bytes before a place for
   one: there is no room.  */
static void
test_no_room (void)
{
  enum { SLAB = 2 << 16, BLOCK = 6000 };
  CHECK (mallopt (M_MMAP_THRESHOLD, 32 << 20) == 1);
  char *first = xmalloc (100000);
  size_t gap = -((uintptr_t) first + malloc_usable_size (first) + 8) % 65536;
  char *pad = xmalloc (gap + 2 * 65536 - 8);
  char *place = xmalloc (SLAB - 8), *after = xmalloc (100000);
  CHECK ((uintptr_t) place % 65536 == 0 && after - place == SLAB);
  memset (pad, mark (pad), malloc_usable_size (pad));
  memset (after, mark (after), malloc_usable_size (after));
  free (place);
  static void *p[1000];
  for (int i = 0; i < 1000; i++)
    {
      p[i] = xmalloc (BLOCK);
      memset (p[i], mark (p[i]), BLOCK);
    }
  for (int i = 0; i < 1000; i++)
    filled (p[i], BLOCK);
  filled (pad, malloc_usable_size (pad));
  filled (after, malloc_usable_size (after));
  CHECK (malloc_usable_size (place = xmalloc (SLAB - 8)) == SLAB - 8);
}

/* Fork while another thread gets memory for descriptions.  */
static void *
many_slabs (void *arg)
{
  while (!holding)
    CHECK (malloc (SMALL) != NULL);
  return arg;
}

static void *
some_slabs (void *arg)
{
  for (int i = 0; i < 100; i++)
    CHECK (malloc (SMALL) != NULL);
  return arg;
}

static void
test_fork_meta (void)
{
  pthread_t t;
  int status;
  free (xmalloc (100));
  hold_meta = true;
  CHECK (pthread_create (&t, NULL, many_slabs, NULL) == 0);
  while (!holding)
    usleep (1000);
  pid_t pid = fork ();
  CHECK (pid >= 0);
  if (pid == 0)
    {
      pthread_t u;
      alarm (20);
      CHECK (pthread_create (&u, NULL, some_slabs, NULL) == 0);
      CHECK (pthread_join (u, NULL) == 0);
      _exit (0);
    }
  CHECK (waitpid (pid, &status, 0) == pid && status == 0);
  CHECK (pthread_join (t, NULL) == 0);
}

/* The heap of a thread grows by more than a slab at a time.  */
static void *
grow (void *arg)
{
  free (xmalloc (100));
  protects = 0;
  for (int i = 0; i < 40000; i++)
    CHECK (xmalloc (1000) != NULL);
  if (protects > 100)
    FAIL ("mprotect was called %d times", protects);
  return arg;
}

static void
test_grow (void)
{
  pthread_t t;
  no_huge_pages ();
  CHECK (pthread_create (&t, NULL, grow, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
}

/* Many threads use the same bins, for their slabs, packs and descriptions.  */
static volatile bool stop;

static void *
share (void *arg)
{
  enum { N = 200 };
  void *p[N];
  static const size_t sizes[] = { SMALL, 1000, 16, 5000 };
  for (unsigned int round = (uintptr_t) arg; !stop; round++)
    {
      size_t n = sizes[round / 16 % 4];
      for (int i = 0; i < N; i++)
	{
	  p[i] = xmalloc (n);
	  *(uintptr_t *) p[i] = (uintptr_t) &p[i];
	  ((uintptr_t *) p[i])[1] = round;
	}
      for (int i = 0; i < N; i++)
	{
	  if (*(uintptr_t *) p[i] != (uintptr_t) &p[i]
	      || ((uintptr_t *) p[i])[1] != round)
	    FAIL ("two threads have the block %p of %zu", p[i], n);
	  free (p[i]);
	}
    }
  return NULL;
}

static void *
come_and_go (void *arg)
{
  for (int i = 0; i < 16; i++)
    free (xmalloc (i * 1000 + 1));
  return arg;
}

static void
test_share (void)
{
  enum { N = 16 };
  pthread_t t[N], u[4];
  one_part = true;
  alarm (100);
  for (uintptr_t i = 0; i < N; i++)
    CHECK (pthread_create (&t[i], NULL, share, (void *) (i * 5)) == 0);
  for (int i = 0; i < 1500; i++)
    {
      for (int j = 0; j < 4; j++)
	CHECK (pthread_create (&u[j], NULL, come_and_go, NULL) == 0);
      for (int j = 0; j < 4; j++)
	CHECK (pthread_join (u[j], NULL) == 0);
    }
  stop = true;
  for (int i = 0; i < N; i++)
    CHECK (pthread_join (t[i], NULL) == 0);
  malloc_trim (0);
  size_t used = mallinfo2 ().uordblks;
  if (used > 1000000)
    FAIL ("%zu bytes are in use after the threads", used);
}

/* Fork while another thread is in malloc_trim, which frees slabs.  */
static void *
trim_always (void *arg)
{
  while (!stop)
    {
      free (xmalloc (SMALL));
      free (xmalloc (9000));
      malloc_trim (0);
    }
  return arg;
}

static void
test_fork_trim (void)
{
  pthread_t t[3];
  for (int i = 0; i < 3; i++)
    CHECK (pthread_create (&t[i], NULL, trim_always, NULL) == 0);
  for (int i = 0; i < 3000; i++)
    {
      pid_t pid = fork ();
      CHECK (pid >= 0);
      if (pid == 0)
	{
	  alarm (20);
	  free (xmalloc (SMALL));
	  _exit (0);
	}
      int status;
      CHECK (waitpid (pid, &status, 0) == pid && status == 0);
    }
  stop = true;
  for (int i = 0; i < 3; i++)
    CHECK (pthread_join (t[i], NULL) == 0);
}

/* A thread that ends first gives its blocks back, and then the memory of its
   arena that is free is released.  The blocks that it frees last are all from
   different slabs.  */
enum { ENDING = 480 * 63, LAST = 126 };
static char *ending[ENDING];

static void *
end_with_packs (void *arg)
{
  static bool last[ENDING];
  for (int i = 0; i < ENDING; i++)
    memset (ending[i] = xmalloc (1000), 1, 1000);
  /* It keeps them from becoming a part of the top chunk.  */
  CHECK (xmalloc (100000) != NULL);
  for (int i = 0; i < LAST; i++)
    last[(i + 1) * (ENDING / (LAST + 1))] = true;
  for (int round = 0; round < 2; round++)
    for (int i = 0; i < ENDING; i++)
      if (last[i] == round)
	free (ending[i]);
  return arg;
}

static void
test_end_order (void)
{
  const char *budget = getenv ("GLIBC_TUNABLES");
  pthread_t t;
  if (budget != NULL && strstr (budget, "trim_overhead=0") != NULL)
    UNSUPPORTED ("nothing is released");
  if (parts () == 1)
    UNSUPPORTED ("the main thread uses the arena too");
  no_huge_pages ();
  CHECK (pthread_create (&t, NULL, end_with_packs, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
  size_t left = 0;
  for (int i = 0; i < ENDING; i++)
    left += present (ending[i], 1);
  /* Each page counts for several blocks.  */
  size_t all = (size_t) ENDING * getpagesize ();
  if (left > all / 3)
    FAIL ("%zu of 100 pages are resident after the thread",  left * 100 / all);
}

/* The same if the user has set a trim threshold.  */
static void
test_end_threshold (void)
{
  CHECK (setenv ("MALLOC_TRIM_THRESHOLD_", "131072", 1) == 0);
  execl ("/proc/self/exe", "tst-small-more", "end_order", NULL);
  FAIL ("cannot run the test again");
}

/* A small chunk was cut from the free one before the thread ends, which is in
   no tree since then.  */
enum { CUT = 2000, CUT_SIZE = 20000 };
static char *cut[CUT];

static void *
end_cut (void *arg)
{
  for (int i = 0; i < CUT; i++)
    memset (cut[i] = xmalloc (CUT_SIZE), 1, CUT_SIZE);
  CHECK (xmalloc (100000) != NULL);
  for (int i = 0; i < CUT; i++)
    free (cut[i]);
  CHECK (malloc (0) != NULL);
  return arg;
}

static void
test_end_cut (void)
{
  const char *budget = getenv ("GLIBC_TUNABLES");
  pthread_t t;
  if (budget != NULL && strstr (budget, "trim_overhead=0") != NULL)
    UNSUPPORTED ("nothing is released");
  if (parts () == 1)
    UNSUPPORTED ("the main thread uses the arena too");
  no_huge_pages ();
  CHECK (pthread_create (&t, NULL, end_cut, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
  size_t left = 0;
  for (int i = 0; i < CUT; i++)
    left += present (cut[i], CUT_SIZE);
  if (left > (size_t) CUT * CUT_SIZE / 3)
    FAIL ("%zu bytes are resident after the thread", left);
}

/* What is counted as released when a thread ends is right.  Only a build with
   -DMALLOC_DEBUG=1 checks that, in mallinfo2.  */
static void *
end_with_holes (void *arg)
{
  enum { N = 100, LARGE = 100000 };
  char *p[N];
  for (int i = 0; i < N; i++)
    memset (p[i] = xmalloc (LARGE), 1, LARGE);
  /* Together they are one free chunk before this one.  */
  CHECK (xmalloc (LARGE) != NULL);
  for (int i = 0; i < N; i++)
    free (p[i]);
  return arg;
}

static void
test_end_count (void)
{
  pthread_t t;
  CHECK (pthread_create (&t, NULL, end_with_holes, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
  CHECK (mallinfo2 ().ordblks > 0);
}

/* A new thread that needs one block takes only a few, also if its bin has full
   packs.  */
static void *
need_one (void *arg)
{
  free (xmalloc (100000));
  size_t before = mallinfo2 ().uordblks;
  void *p = xmalloc (1000);
  size_t after = mallinfo2 ().uordblks;
  if (after > before + 8 * 1024)
    FAIL ("for one block a thread takes %zu bytes", after - before);
  free (p);
  return arg;
}

static void
test_need_one (void)
{
  enum { N = 20000 };
  static void *p[N];
  pthread_t t;
  one_part = true;
  for (int i = 0; i < N; i++)
    p[i] = xmalloc (1000);
  for (int i = 0; i < N; i++)
    free (p[i]);
  CHECK (pthread_create (&t, NULL, need_one, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
}

/* Threads that start at the same time, the first ones after the main thread,
   share no slab if there are as many CPUs.  */
static void *
start_together (void *arg)
{
  pthread_barrier_wait (&barrier);
  slow_meta = true;
  *(void **) arg = xmalloc (1000);
  pthread_barrier_wait (&barrier);
  free (*(void **) arg);
  return arg;
}

static void
test_start (void)
{
  int n = MIN (parts () - 1, 8);
  if (n < 2)
    UNSUPPORTED ("needs 3 CPUs and arenas");
  pthread_t t[n];
  void *p[n];
  free (xmalloc (1000));
  CHECK (pthread_barrier_init (&barrier, NULL, n) == 0);
  for (int i = 0; i < n; i++)
    CHECK (pthread_create (&t[i], NULL, start_together, &p[i]) == 0);
  for (int i = 0; i < n; i++)
    CHECK (pthread_join (t[i], NULL) == 0);
  for (int i = 0; i < n; i++)
    for (int j = 0; j < i; j++)
      if ((uintptr_t) p[i] >> 16 == (uintptr_t) p[j] >> 16)
	FAIL ("two of %d threads share a slab", n);
}

/* A thread that has no memory for a pack can free blocks.  */
enum { OTHERS = 10000 };

static void *
free_others (void *arg)
{
  void **p = arg;
  for (int i = 0; i < OTHERS; i++)
    free (p[i]);
  return arg;
}

static void
test_free_no_pack (void)
{
  static void *p[OTHERS];
  pthread_t t;
  for (int i = 0; i < OTHERS; i++)
    p[i] = xmalloc (1000);
  no_meta = true;
  size_t tiny = 0;
  while (malloc_usable_size (xmalloc (16)) == 16)
    CHECK (tiny++ < 10000000);
  size_t before = mallinfo2 ().uordblks;
  CHECK (pthread_create (&t, NULL, free_others, p) == 0);
  CHECK (pthread_join (t, NULL) == 0);
  size_t after = mallinfo2 ().uordblks;
  if (after + OTHERS * 900 > before)
    FAIL ("%zu bytes are in use before and %zu after", before, after);
}

/* The program needs much memory for one size after the other.  What was kept of
   the others is used for the next.  */
static void
test_turn (void)
{
  static const size_t sizes[]
    = { 24, 112, 448, 1200, 4000, 15000, 48, 900, 8000, 60000, 80, 640 };
  enum { SIZES = sizeof sizes / sizeof sizes[0], BYTES = 16 << 20 };
  static void *p[BYTES / 24];
  uint64_t x = 1;
  size_t most = 0;
  no_huge_pages ();
  memset (p, 1, sizeof p);
  size_t before = resident ();
  for (int round = 0; round < 2; round++)
    for (int s = 0; s < SIZES; s++)
      {
	size_t n = BYTES / sizes[s];
	for (size_t i = 0; i < n; i++)
	  memset (p[i] = xmalloc (sizes[s]), 1, sizes[s]);
	most = MAX (most, resident () - before);
	for (size_t i = n - 1; i > 0; i--)
	  {
	    x = x * 6364136223846793005 + 1;
	    size_t j = (x >> 32) % (i + 1);
	    void *q = p[i];
	    p[i] = p[j];
	    p[j] = q;
	  }
	for (size_t i = 0; i < n; i++)
	  free (p[i]);
      }
  if (most > 6 * (size_t) BYTES)
    FAIL ("%zu bytes are resident for at most %d in use", most, BYTES);
}

/* A thread that only frees keeps at most one pack of each size.  */
enum { EATERS = 8, EATEN = 500 };
static const size_t eaten[] = { 600, 700, 800, 900, 1000, 1200, 1500, 2000 };
enum { KINDS = sizeof eaten / sizeof eaten[0] };
static void *food[EATERS][KINDS][EATEN];

static void *
eat (void *arg)
{
  void *(*p)[EATEN] = arg;
  for (int k = 0; k < KINDS; k++)
    for (int i = 0; i < EATEN; i++)
      free (p[k][i]);
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  return arg;
}

static void
test_eaters (void)
{
  pthread_t t[EATERS];
  CHECK (pthread_barrier_init (&barrier, NULL, EATERS + 1) == 0);
  free (xmalloc (100));
  size_t before = mallinfo2 ().uordblks;
  for (int j = 0; j < EATERS; j++)
    for (int k = 0; k < KINDS; k++)
      for (int i = 0; i < EATEN; i++)
	food[j][k][i] = xmalloc (eaten[k]);
  for (int j = 0; j < EATERS; j++)
    CHECK (pthread_create (&t[j], NULL, eat, food[j]) == 0);
  pthread_barrier_wait (&barrier);
  size_t kept = mallinfo2 ().uordblks - before;
  pthread_barrier_wait (&barrier);
  for (int j = 0; j < EATERS; j++)
    CHECK (pthread_join (t[j], NULL) == 0);
  /* A pack has at most 64 KiB.  The main thread has two of each size.  */
  size_t most = (EATERS + 2) * KINDS * (64 << 10) + (300 << 10);
  if (kept > most)
    FAIL ("the threads keep %zu bytes instead of %zu", kept, most);
}

/* Threads of different parts have much memory one after the other, and need no
   more than one of them does.  All of them stay, so that no part gives back
   what it has kept.  */
enum { TAKERS = 4, TAKE = 200000, TAKE_SIZE = 100 };

static void *
take (void *arg)
{
  static void *p[TAKE];
  for (int j = 0; j < TAKERS; j++)
    {
      pthread_barrier_wait (&barrier);
      if (j == (intptr_t) arg)
	for (int round = 0; round < 3; round++)
	  {
	    for (int i = 0; i < TAKE; i++)
	      {
		p[i] = xmalloc (TAKE_SIZE);
		memset (p[i], mark (p[i]), TAKE_SIZE);
	      }
	    for (int i = 0; i < TAKE; i++)
	      {
		filled (p[i], TAKE_SIZE);
		free (p[i]);
	      }
	  }
    }
  if (pthread_barrier_wait (&barrier) == PTHREAD_BARRIER_SERIAL_THREAD)
    {
      size_t most = TAKE * (TAKE_SIZE + 12L) * 3 / 2;
      if (mallinfo2 ().arena > most)
	FAIL ("the heap has %zu bytes, more than %zu", mallinfo2 ().arena,
	      most);
    }
  pthread_barrier_wait (&barrier);
  return NULL;
}

static void
test_takers (void)
{
  pthread_t t[TAKERS];
  CHECK (pthread_barrier_init (&barrier, NULL, TAKERS) == 0);
  for (intptr_t j = 0; j < TAKERS; j++)
    CHECK (pthread_create (&t[j], NULL, take, (void *) j) == 0);
  for (int j = 0; j < TAKERS; j++)
    CHECK (pthread_join (t[j], NULL) == 0);
}

/* What a thread leaves to the next one counts as free, and the next one can use
   it.  */
static void *
use_some (void *arg)
{
  void *p[40];
  for (size_t n = 1; n <= SMALL; n = malloc_usable_size (p[0]) + 1)
    {
      for (int i = 0; i < 40; i++)
	{
	  p[i] = xmalloc (n);
	  memset (p[i], mark (p[i]), MIN (n, 100));
	}
      for (int i = 0; i < 40; i++)
	{
	  filled (p[i], MIN (n, 100));
	  if (i > 0)
	    free (p[i]);
	}
      free (p[0]);
    }
  return arg;
}

static void
test_left (void)
{
  pthread_t t;
  free (xmalloc (100));
  for (int i = 0; i < 30; i++)
    {
      size_t before = mallinfo2 ().uordblks;
      CHECK (pthread_create (&t, NULL, use_some, NULL) == 0);
      CHECK (pthread_join (t, NULL) == 0);
      size_t after = mallinfo2 ().uordblks;
      if (after > before + 10000 || (i > 0 && before > after + 10000))
	FAIL ("%zu bytes are in use before and %zu after", before, after);
    }
}

/* The last thread of a part gives back what the part has kept, too.  */
enum { PEAK = 60000 };
static char *peak[PEAK];

static void *
peaks (void *arg)
{
  for (int round = 0; round < 5; round++)
    {
      for (int i = 0; i < PEAK; i++)
	memset (peak[i] = xmalloc (1000), 1, 1000);
      if (round == 0)
	CHECK (xmalloc (100000) != NULL);
      for (int j = 0; j < 61; j++)
	for (int i = j; i < PEAK; i += 61)
	  free (peak[i]);
    }
  return arg;
}

static void
test_end_peaks (void)
{
  const char *budget = getenv ("GLIBC_TUNABLES");
  pthread_t t;
  if (budget != NULL && strstr (budget, "trim_overhead=0") != NULL)
    UNSUPPORTED ("nothing is released");
  if (parts () == 1)
    UNSUPPORTED ("the main thread uses the arena too");
  no_huge_pages ();
  free (xmalloc (100));
  CHECK (pthread_create (&t, NULL, peaks, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
  size_t left = 0;
  for (int i = 0; i < PEAK; i++)
    left += present (peak[i], 1);
  size_t all = (size_t) PEAK * getpagesize ();
  if (left > all / 10)
    FAIL ("%zu of 100 pages are resident after the thread",  left * 100 / all);
}

#define T(name) { #name, test_##name }
static const struct { const char *name; void (*test) (void); } tests[]
  = { T (keep), T (first_leaf), T (border_no_meta), T (find_place),
      T (other_arena), T (trim_end), T (no_cache), T (clock), T (trim_both),
      T (trim_parts), T (sums), T (realloc_more), T (mapped),
      T (descriptions), T (used), T (no_room), T (fork_meta), T (grow), T (share),
      T (fork_trim), T (end_order), T (end_count), T (need_one),
      T (end_threshold), T (end_cut),
      T (start), T (free_no_pack), T (turn), T (eaters), T (takers), T (left),
      T (end_peaks), T (no_cache_again) };
enum { TESTS = sizeof tests / sizeof tests[0] };

int
main (int argc, char **argv)
{
  int failed = 0;
  check_hymalloc ();
  if (no_slabs ())
    UNSUPPORTED ("small blocks do not come from slabs");
  for (int i = 0; i < TESTS; i++)
    if (argc == 2 && strcmp (argv[1], tests[i].name) == 0)
      {
	alarm (100);
	tests[i].test ();
	return 0;
      }
  CHECK (argc == 1);
  /* Not the last one, which needs a tunable.  */
  for (int i = 0; i < TESTS - 1; i++)
    {
      int status;
      pid_t pid = fork ();
      CHECK (pid >= 0);
      if (pid == 0)
	{
	  execl ("/proc/self/exe", argv[0], tests[i].name, NULL);
	  _exit (1);
	}
      CHECK (waitpid (pid, &status, 0) == pid);
      if (status != 0 && !(WIFEXITED (status) && WEXITSTATUS (status) == 77))
	{
	  printf ("%s: status %#x\n", tests[i].name, status);
	  failed++;
	}
    }
  return failed > 0;
}

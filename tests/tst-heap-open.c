/* How much of a heap a thread makes accessible: not much more than it uses at
   first, and whole huge pages once it has used as much as one, since the system
   uses a huge page only if all of it is accessible when it is first written.
   And that all of a huge page goes back if the heap gets smaller.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/param.h>
#include <sys/wait.h>
#include <unistd.h>

enum { BLOCK = 1000, STEP = 64 };	/* Look after so many blocks.  */
#define HEAP (64UL << 20)

static size_t huge, page;
static int looks, whole;
static int all_huge;		/* With glibc.malloc.hugetlb, a heap starts with one.  */

/* The end of the accessible part of the heap that starts at START.  */
static uintptr_t
accessible (uintptr_t start)
{
  FILE *f = fopen ("/proc/self/maps", "r");
  char line[512];
  uintptr_t lo, hi, end = start;
  char prot[8];
  CHECK (f != NULL);
  /* With names for mappings, it can be more than one.  */
  while (fgets (line, sizeof line, f) != NULL)
    if (sscanf (line, "%lx-%lx %7s", &lo, &hi, prot) == 3
	&& strcmp (prot, "rw-p") == 0 && lo <= end && hi > end)
      end = hi;
  fclose (f);
  return MIN (end, start + HEAP);
}

/* The bytes from START to END, in one heap, that are in memory.  */
static size_t
resident_part (uintptr_t start, uintptr_t end)
{
  static unsigned char in[HEAP / 4096];
  size_t bytes = 0;
  start &= -page;
  CHECK (mincore ((void *) start, end - start, in) == 0);
  for (size_t i = 0; i < (end - start) / page; i++)
    bytes += (in[i] & 1) * page;
  return bytes;
}

/* The same for the heap that starts at START.  */
static size_t
resident (uintptr_t start)
{
  return resident_part (start, start + HEAP);
}

/* Allocate and write BYTES in blocks of SIZE, and add them to *LIST.  Return the
   heap of the last one.  */
static uintptr_t
fill (void **list, size_t bytes, size_t size)
{
  uintptr_t heap = 0;
  for (size_t i = 0; i < bytes; i += size)
    {
      void **p = malloc (size);
      CHECK (p != NULL);
      memset (p, 1, size);
      *p = *list;
      *list = p;
      heap = (uintptr_t) p & -HEAP;
    }
  return heap;
}

static void
free_all (void *list)
{
  while (list != NULL)
    {
      void **p = list;
      list = *p;
      free (p);
    }
}

/* Whole huge pages are accessible now, though a thread that uses little memory
   for each of many sizes gets none.  */
static void
check_whole (uintptr_t heap)
{
  if (3 * huge <= HEAP && (accessible (heap) - heap) % huge != 0)
    FAIL ("%zu bytes are accessible, no multiple of %zu",
	  accessible (heap) - heap, huge);
}

/* Large blocks count as used memory too: two small ones do not matter.  */
static void *
large (void *arg)
{
  void *small[] = { malloc (24), malloc (100) }, *list = NULL;
  CHECK (small[0] != NULL && small[1] != NULL);
  /* It would be a multiple by chance with half of the steps of half a page.  */
  for (int i = 0; i < 4; i++)
    {
      uintptr_t heap = fill (&list, 3 * huge / 4, 100000);
      if (i > 0)
	check_whole (heap);
    }
  free_all (list);
  free (small[0]);
  free (small[1]);
  return arg;
}

/* After the last block of a heap that is full, nothing is in memory.  */
static void *
full_heap (void *arg)
{
  uintptr_t heap = 0, last = 0;
  for (size_t bytes = 0; bytes < 2 * HEAP; bytes += 40000)
    {
      uintptr_t p = (uintptr_t) malloc (40000);
      CHECK (p != 0);
      memset ((void *) p, 1, 40000);
      if (heap == 0)
	heap = p & -HEAP;
      if ((p & -HEAP) != heap)
	break;
      last = MAX (last, p + 40000);
    }
  uintptr_t end = accessible (heap);
  CHECK (last != 0 && last <= end);
  /* The rest of the last slab, and the top chunk, which needs a page.  */
  last += (128 << 10) + 2 * page;
  if (last < end && resident_part (last, end) > 0)
    FAIL ("%zu of the last %zu bytes are in memory",
	  resident_part (last, end), (size_t) (end - last));
  return arg;
}

/* Several threads that use one arena, but little each.  They take turns.  */
enum { SHARERS = 8, TURNS = 10 };
static pthread_barrier_t barrier;

static void *
sharer (void *arg)
{
  int number = (uintptr_t) arg;
  for (int i = 0; i < SHARERS * TURNS; i++)
    {
      pthread_barrier_wait (&barrier);
      if (i % SHARERS != number)
	continue;
      char *p = malloc (100000);
      CHECK (p != NULL);
      memset (p, 1, 100000);
      uintptr_t heap = (uintptr_t) p & -HEAP;
      size_t rest = accessible (heap) - (uintptr_t) p;
      /* Not in the main arena, where the start of a heap is something else.  */
      if (((uintptr_t *) address_of (p))[-1] & 4 && rest > huge / 2 + (128 << 10))
	FAIL ("%zu bytes are accessible after a block of one of %d threads",
	      rest, SHARERS);
    }
  pthread_barrier_wait (&barrier);
  return arg;
}

static void *
shared (void *arg)
{
  pthread_t t[SHARERS];
  if (8 * huge > HEAP)
    return arg;
  CHECK (mallopt (M_ARENA_MAX, 2) == 1);
  CHECK (pthread_barrier_init (&barrier, NULL, SHARERS) == 0);
  for (uintptr_t i = 0; i < SHARERS; i++)
    CHECK (pthread_create (&t[i], NULL, sharer, (void *) i) == 0);
  for (int i = 0; i < SHARERS; i++)
    CHECK (pthread_join (t[i], NULL) == 0);
  return arg;
}

/* Blocks of all sizes, and all are kept: slabs of large blocks are long mostly
   free after they were made, but that does not matter for a large heap.  */
static void *
mixed (void *arg)
{
  size_t before = 0, size = 100000;
  int steps = 0, wide = 0;
  if (32 * huge > HEAP)
    return arg;
  /* The first block tells the heap.  A small one can be one that another thread
     has used before, elsewhere.  */
  char *p = malloc (size);
  CHECK (p != NULL);
  uintptr_t heap = (uintptr_t) p & -HEAP;
  unsigned int random = 1;
  for (size_t bytes = size, i = 0; bytes < HEAP; bytes += size, i++)
    {
      random = random * 1103515245 + 12345;
      /* As many bytes in blocks of 32 to 64 KiB as in those of 16 to 32.  */
      size = (16 + (random >> 16) % 16) << (random >> 8) % 12;
      p = malloc (size);
      CHECK (p != NULL);
      memset (p, 1, size);
      if (i % 16 != 0)
	continue;
      size_t open = accessible (heap) - heap;
      if (before >= HEAP / 2 && open > before)
	{
	  steps++;
	  wide += open - before >= huge;
	}
      before = open;
    }
  if (steps == 0 || wide < steps / 2)
    FAIL ("only %d of %d steps were whole huge pages", wide, steps);
  return arg;
}

/* A number from a file, or 0.  */
static size_t
number (const char *name, const char *before)
{
  char line[256];
  size_t n = 0;
  FILE *f = fopen (name, "r");
  while (f != NULL && fgets (line, sizeof line, f) != NULL)
    if (strncmp (line, before, strlen (before)) == 0)
      n += strtoul (line + strlen (before), NULL, 10);
  if (f != NULL)
    fclose (f);
  return n;
}

/* What is given back does not count for the container either, though it was a part
   of huge pages.  Other programs in the container can use more memory in this
   time: main tries it again then.  */
static void *
container (void *arg)
{
  static const char *file = "/sys/fs/cgroup/memory.current";
  size_t n = 32 * huge / 100000, before = number (file, "");
  char **p = calloc (n, sizeof *p);
  CHECK (p != NULL);
  if (32 * huge > 2 * HEAP || before == 0)
    return arg;
  for (size_t i = 0; i < n; i++)
    {
      CHECK ((p[i] = malloc (100000)) != NULL);
      memset (p[i], 1, 100000);
    }
  /* There may be no huge pages now.  */
  if (number ("/proc/self/smaps_rollup", "AnonHugePages:") * 1024 < 16 * huge)
    return arg;
  for (size_t i = 0; i < n; i++)
    if (i % 10 != 0)
      free (p[i]);
  malloc_trim (0);
  size_t after = number (file, "");
  if (after > before && after - before > 16 * huge)
    FAIL ("%zu bytes are still in the container for %zu used ones",
	  after - before, n / 10 * 100000);
  return arg;
}

/* One block of each size: most of the memory for small blocks is not used, and
   must not become huge pages, except EXTRA bytes.  The thread has used HEAP
   before, if it is not 0.  */
static void
few_of_each (uintptr_t heap, size_t extra)
{
  size_t bytes = 0, before = heap == 0 ? 0 : resident (heap);
  for (size_t n = 1024; n < 65536; n *= 2)
    for (int i = 1; i <= 8; i++)
      {
	size_t size = n + n / 8 * i;
	char *p = malloc (size);
	CHECK (p != NULL);
	memset (p, 1, size);
	bytes += size;
	if (heap == 0)
	  heap = (uintptr_t) p & -HEAP;
	CHECK (((uintptr_t) p & -HEAP) == heap);
      }
  size_t in = resident (heap) - before;
  /* Each size uses whole pages.  */
  if (in > 2 * bytes + (1 << 20) + 6 * 8 * 2 * page + extra)
    FAIL ("%zu more bytes are in memory, only %zu are used", in, bytes);
}

static void *
sparse (void *arg)
{
  few_of_each (0, 0);
  return arg;
}

/* That most of the memory was used before does not matter for long.  The next two
   huge pages are too many: only then half of the last four is not used.  */
static void *
sparse_later (void *arg)
{
  void *list = NULL;
  if (8 * huge <= HEAP)
    few_of_each (fill (&list, 4 * huge, BLOCK), 2 * huge);
  return arg;
}

/* Use little more than two huge pages, and free all.  */
static void *
give_back (void *arg)
{
  size_t n = 2 * huge + huge / 8;
  void *list = NULL;
  if (3 * huge > HEAP)
    return arg;
  uintptr_t heap = fill (&list, n, BLOCK);
  size_t before = resident (heap);
  CHECK (before >= n);
  free_all (list);
  malloc_trim (0);
  if (resident (heap) > 1 << 20)
    FAIL ("%zu of %zu bytes are still in memory", resident (heap), before);

  /* And if the heap cannot get smaller, since its end is used.  */
  list = NULL;
  heap = fill (&list, n, 100000);
  free_all (*(void **) list);
  malloc_trim (0);
  if (resident (heap) > 1 << 20)
    FAIL ("%zu bytes are in memory for one block", resident (heap));
  free (list);
  return arg;
}

static void *
thread (void *arg)
{
  uintptr_t heap = 0, high = 0;
  size_t others = 0;		/* Bytes in the heaps before.  */
  void **list = NULL;
  /* Two heaps, or almost: with pages of 64 KiB no huge page fits into one.  */
  for (size_t bytes = 0; bytes < HEAP + HEAP / 4; )
    {
      for (int i = 0; i < STEP; i++, bytes += BLOCK)
	{
	  void **p = malloc (BLOCK);
	  CHECK (p != NULL);
	  memset (p, 1, BLOCK);
	  *p = list;
	  list = p;
	  uintptr_t in = (uintptr_t) p & -HEAP;
	  if (in != heap)
	    {
	      if (heap != 0)
		others += HEAP;
	      heap = in;
	      high = 0;
	    }
	  high = MAX (high, (uintptr_t) p + BLOCK - heap);
	}
      size_t open = accessible (heap) - heap;
      CHECK (open >= high);
      /* Not all blocks that are ready to be used were returned yet, 1 MiB at
	 most, and there can be as much again.  */
      size_t used = others + high;
      if (used < 200000 && open > 1 << 20 && !all_huge)
	FAIL ("%zu bytes are accessible, only %zu are used", open, used);
      if (open > high + (1 << 20) + MIN (used + (1 << 20), huge))
	FAIL ("%zu of %zu bytes are accessible, %zu are used", open, HEAP, high);
      if (used >= 2 * huge || (others != 0 && huge < HEAP))
	{
	  /* With vm.overcommit_memory=2, a full heap gives the rest back.  */
	  if (open % huge != 0
	      && (open <= HEAP - huge
		  || number ("/proc/sys/vm/overcommit_memory", "") != 2))
	    FAIL ("%zu bytes are accessible, no multiple of %zu", open, huge);
	  whole++;
	}
      looks++;
    }
  free_all (list);
  return arg;
}

int
main (void)
{
  check_hymalloc ();
  if (arena_max () == 1)
    UNSUPPORTED ("there is no heap");
  if (getenv ("MALLOC_TOP_PAD_") != NULL)
    UNSUPPORTED ("more memory than needed is wanted");
  page = sysconf (_SC_PAGESIZE);
  huge = page * (page / 8);
  pthread_t t;
  int status;
  const char *tunables = getenv ("GLIBC_TUNABLES");
  all_huge = tunables != NULL && strstr (tunables, "hugetlb") != NULL;
  /* Each with a new heap.  */
  void *(*const parts[]) (void *) = { sparse, sparse_later, give_back, large,
				    full_heap, shared, mixed, container };
  for (int i = 0; i < 8 && !all_huge; i++)
    {
      int tries = parts[i] == container ? 5 : 1;
      do
	{
	  pid_t pid = fork ();
	  CHECK (pid >= 0);
	  if (pid == 0)
	    {
	      CHECK (pthread_create (&t, NULL, parts[i], NULL) == 0
		     && pthread_join (t, NULL) == 0);
	      exit (0);
	    }
	  CHECK (waitpid (pid, &status, 0) == pid);
	}
      while (status != 0 && --tries > 0);
      CHECK (status == 0);
    }
  CHECK (pthread_create (&t, NULL, thread, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
  CHECK (looks > 100);
  CHECK (whole > 0 || huge >= HEAP / 2);
  return 0;
}

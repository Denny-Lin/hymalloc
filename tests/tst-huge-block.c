/* Where a block that has a mapping of its own lies: on the boundary of a huge
   page if it has room for one, since the system uses a huge page only if all of
   it is mapped when it is first written.  And that nothing else stays mapped,
   that it still works if there is just room for the block, and that realloc,
   calloc, memalign and mallinfo2 still fit to it.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <malloc.h>
#include <pthread.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

static size_t huge, page;

/* Bytes that the process has mapped (0) or in memory (1).  */
static size_t
statm (int what)
{
  FILE *f = fopen ("/proc/self/statm", "r");
  size_t v[2];
  CHECK (f != NULL && fscanf (f, "%zu %zu", &v[0], &v[1]) == 2);
  fclose (f);
  return v[what] * page;
}

static void
check_place (void *mem, size_t bytes)
{
  CHECK (mem != NULL);
  size_t usable = malloc_usable_size (mem);
  CHECK (usable >= bytes);
  if (((uintptr_t) mem - 16) % huge != 0)
    FAIL ("a block of %zu bytes is %zu bytes after the boundary", bytes,
	  (uintptr_t) mem % huge);
  /* All of the last huge page, only if the block uses most of it.  A block
     needs 8 bytes more, a multiple of 16 in all, and then 16.  */
  size_t size = ((bytes + 8 + 15) & -16UL) + 16;
  size = (size + page - 1) & -page;
  if (size > huge && size % huge > huge / 2)
    size += huge - size % huge;
  if (usable != size - 24)
    FAIL ("a block of %zu bytes has %zu, and not %zu", bytes, usable,
	  size - 24);
}

static size_t
sizes (int i)
{
  const size_t s[] = { huge - 16, huge, huge + 1, huge + huge / 4,
		       huge + huge / 2 - 64, huge + huge / 2 + page,
		       2 * huge - page - 64, 2 * huge - 64, 2 * huge,
		       3 * huge + huge / 8, 0 };
  return s[i];
}

static void *
places (void *arg)
{
  for (int i = 0; sizes (i) != 0; i++)
    {
      void *a = malloc (sizes (i)), *b = malloc (sizes (i));
      check_place (a, sizes (i));
      check_place (b, sizes (i));
      memset (a, 1, 100);
      free (a);
      void *c = calloc (1, sizes (i));
      check_place (c, sizes (i));
      for (size_t j = 0; j < sizes (i); j += page / 2)
	CHECK (((char *) c)[j] == 0);
      free (c);
      free (b);
    }
  return arg;
}

static void
again (void)
{
  /* The first call brings what the process needs itself.  */
  places (NULL);
  size_t before = statm (0);
  struct mallinfo2 m = mallinfo2 ();
  CHECK (m.hblks == 0 && m.hblkhd == 0);
  for (int i = 0; i < 20; i++)
    places (NULL);
  if (statm (0) > before + huge / 2)
    FAIL ("%zu bytes more are mapped", statm (0) - before);

  void *p = malloc (3 * huge);
  m = mallinfo2 ();
  CHECK (m.hblks == 1 && m.hblkhd == 3 * huge + page);
  free (p);
  p = malloc (3 * huge - 100);
  m = mallinfo2 ();
  CHECK (m.hblks == 1 && m.hblkhd == 3 * huge);
  free (p);
}

static void
resize (void)
{
  size_t n = huge + huge / 4;
  unsigned char *p = malloc (n);
  check_place (p, n);
  for (size_t i = 0; i < n; i += 1000)
    p[i] = i / 1000;
  p = realloc (p, 3 * huge);
  CHECK (p != NULL);
  for (size_t i = 0; i < n; i += 1000)
    CHECK (p[i] == (unsigned char) (i / 1000));
  memset (p + n, 1, 3 * huge - n);
  p = realloc (p, 100);
  CHECK (p != NULL && p[0] == 0);
  free (p);
  for (size_t a = 32; a <= 4 * huge; a *= 2)
    {
      p = memalign (a, n);
      CHECK (p != NULL && (uintptr_t) p % a == 0
	     && malloc_usable_size (p) >= n);
      p[0] = p[n - 1] = 1;
      free (p);
    }
}

/* There is room for the block, but not for a search for the boundary.  */
static void
little_room (void)
{
  size_t n = 2 * huge + huge / 4;
  struct rlimit l = { statm (0) + n + huge / 4, RLIM_INFINITY };
  CHECK (setrlimit (RLIMIT_AS, &l) == 0);
  errno = 0;
  char *p = malloc (n);
  if (p == NULL)
    FAIL ("no block of %zu bytes, though there is room", n);
  CHECK (errno == 0);
  p[0] = p[n - 1] = 1;
  CHECK (malloc (n) == NULL && errno == ENOMEM);
  free (p);
  p = malloc (n);
  CHECK (p != NULL);
  free (p);
}

/* What is not needed of the last huge page is not used.  */
static void
memory (void)
{
  size_t n = 2 * huge + huge / 4, before = statm (1);
  char *p = malloc (n);
  CHECK (p != NULL);
  memset (p, 1, n);
  size_t more = statm (1) - before;
  if (more > n + huge / 8 + 32 * page)
    FAIL ("%zu bytes are in memory for %zu", more, n);
  free (p);
  if (statm (1) > before + huge / 8 + 32 * page)
    FAIL ("%zu bytes stay in memory", statm (1) - before);
}

static void *
thread (void *arg)
{
  /* The first block of a thread is in the heap that is made for it.  */
  free (malloc (100000));
  return places (arg);
}

static void
threads (void)
{
  pthread_t t[8];
  for (int i = 0; i < 8; i++)
    CHECK (pthread_create (&t[i], NULL, thread, NULL) == 0);
  for (int i = 0; i < 8; i++)
    CHECK (pthread_join (t[i], NULL) == 0);
  struct mallinfo2 m = mallinfo2 ();
  CHECK (m.hblks == 0 && m.hblkhd == 0);
}

int
main (void)
{
  check_hymalloc ();
  const char *tunables = getenv ("GLIBC_TUNABLES");
  if (tunables != NULL && strstr (tunables, "hugetlb=2") != NULL)
    UNSUPPORTED ("the blocks have real huge pages");
  page = sysconf (_SC_PAGESIZE);
  huge = page * (page / 8);
  /* So that all of them have mappings of their own.  */
  CHECK (mallopt (M_MMAP_THRESHOLD, 1 << 20) == 1);
  /* Not all of these are written, but the memory test needs 2.25 huge pages,
     and the system can promise less than 40 of them.  */
  void *(*mapping) = malloc (40 * huge);
  if (mapping == NULL)
    UNSUPPORTED ("there is too little memory");
  free (mapping);
  void (*const parts[]) (void) = { again, resize, little_room, memory, threads };
  for (int i = 0; i < 5; i++)
    {
      int status;
      pid_t pid = fork ();
      CHECK (pid >= 0);
      if (pid == 0)
	{
	  parts[i] ();
	  exit (0);
	}
      CHECK (waitpid (pid, &status, 0) == pid);
      if (status != 0)
	FAIL ("part %d has status %d", i, status);
    }
  return 0;
}

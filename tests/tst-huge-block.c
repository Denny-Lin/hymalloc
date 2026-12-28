/* Where a block that has a mapping of its own lies.  From 2 MiB on, each starts at
   another place, in up to 1/64 more.  If the system uses huge pages and the block
   can use whole ones, that is one page before the boundary of one, since the
   system uses a huge page only if all of it is mapped when it is first written.
   And that nothing else stays mapped or gets into memory, that it still works if
   there is just room for the block, and that realloc, calloc, memalign and
   mallinfo2 still fit to it.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <fcntl.h>
#include <malloc.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

/* Bytes: 2 MiB, which is a huge page with pages of 4 KiB, and a page.  */
static size_t huge, page;

/* Whether large blocks start at the boundary of a huge page: only if the system
   uses them, and only if they have 2 MiB.  */
static bool boundary;

/* Whether mmap gives addresses at different distances from a boundary, whatever
   the system does itself: some versions of Linux look for one.  */
static bool shift;

/* Whether mmap puts a small mapping just before the last page in front of a
   boundary.  */
static bool at_end;
/* Make the end of an ordinary mapping coincide with a huge page boundary.  */
static bool aligned_end;

/* For cut_failure, put the start halfway into a huge page so there is
   something to cut off at both ends.  */
enum { PREFIX = 1, SUFFIX = 2 };
/* These are read and written by callbacks inside the call to malloc.  */
static volatile unsigned refuse, refused;
static uintptr_t first, limit;

void *
mmap (void *addr, size_t len, int prot, int flags, int fd, off_t offset)
{
  static _Atomic unsigned calls;
  size_t skip = 0;
  if (refuse && addr == NULL && len >= 2 * huge)
    {
      char *p = (char *) syscall (SYS_mmap, addr, len + huge, prot, flags, fd,
				  offset);
      CHECK (p != MAP_FAILED);
      skip = (huge / 2 - (uintptr_t) p) % huge;
      if (skip != 0)
	CHECK (syscall (SYS_munmap, p, skip) == 0);
      CHECK (syscall (SYS_munmap, p + skip + len, huge - skip) == 0);
      first = (uintptr_t) p + skip;
      limit = first + len;
      return p + skip;
    }
  if (addr == NULL && ((at_end && len < huge) || (aligned_end && len >= huge)))
    {
      char *p = (char *) syscall (SYS_mmap, addr, len + huge, prot, flags, fd,
				  offset);
      CHECK (p != MAP_FAILED);
      skip = -((uintptr_t) p + len + (at_end ? page : 0)) % huge;
      if (skip != 0)
	CHECK (syscall (SYS_munmap, p, skip) == 0);
      CHECK (syscall (SYS_munmap, p + skip + len, huge - skip) == 0);
      return p + skip;
    }
  if (shift && addr == NULL && len >= huge)
    {
      unsigned i = calls++;
      size_t n = huge / page;
      skip = (i % 4 == 0 ? 0 : i % 4 == 1 ? n - 1 : i * 37 % n) * page;
    }
  char *p = (char *) syscall (SYS_mmap, addr, len + skip, prot, flags, fd,
			      offset);
  if (p == MAP_FAILED || skip == 0)
    return p;
  CHECK (syscall (SYS_munmap, p, skip) == 0);
  return p + skip;
}

int
munmap (void *addr, size_t len)
{
  if (refuse && len < huge)
    {
      unsigned end = (uintptr_t) addr == first ? PREFIX
		     : (uintptr_t) addr + len == limit ? SUFFIX : 0;
      if (refuse & end)
	{
	  refused |= end;
	  errno = ENOMEM;
	  return -1;
	}
    }
  return syscall (SYS_munmap, addr, len);
}

/* Bytes that the process has mapped.  Keep stdio out of this measurement:
   its own buffers can create heap space for the block being tested.  */
static size_t
mapped_bytes (void)
{
  char buf[128], *end;
  int fd = open ("/proc/self/statm", O_RDONLY);
  CHECK (fd >= 0);
  ssize_t n = read (fd, buf, sizeof buf - 1);
  CHECK (n > 0);
  close (fd);
  buf[n] = '\0';
  size_t v = strtoul (buf, &end, 10);
  CHECK (v != 0 && *end == ' ');
  return v * page;
}

/* Bytes of its own that it has in memory, and not of files: a process gets those
   of the code it runs 16 pages at a time after fork.  Not from statm, where some
   versions of Linux leave out what each CPU has not added yet.  */
static size_t
in_memory (void)
{
  FILE *f = fopen ("/proc/self/smaps_rollup", "r");
  size_t kb = 0;
  char line[256];
  if (f == NULL)
    UNSUPPORTED ("the system does not tell what is in memory");
  while (kb == 0 && fgets (line, sizeof line, f) != NULL)
    sscanf (line, "Anonymous: %zu", &kb);
  fclose (f);
  CHECK (kb != 0);
  return kb * 1024;
}

/* What a mapping for BYTES needs whose chunk starts at OFFSET: 8 bytes more, a
   multiple of 16 in all, then 16, and whole pages.  */
static size_t
pages_at (size_t bytes, size_t offset)
{
  size_t size = offset + ((bytes + 8 + 15) & -16UL) + 16;
  return (size + page - 1) & -page;
}

static size_t
pages (size_t bytes)
{
  return pages_at (bytes, 0);
}

/* The same, with all of the last huge page if the block is at least a huge page
   and uses more than half of the last, or 0 if it does not get whole ones.  */
static size_t
whole (size_t bytes)
{
  size_t size = pages (bytes) - page, rest = size % huge;
  if (!boundary || size < huge || (rest != 0 && rest <= huge / 2))
    return 0;
  return page + size + (rest == 0 ? 0 : huge - rest);
}

/* Where the chunk starts in its mapping, which is in front of it.  */
static size_t
offset (void *mem)
{
  /* The compiler knows that this is not part of the block.  */
  size_t *p = mem;
  __asm__ ("" : "+r" (p));
  return p[-2];
}

/* All that is mapped for a block.  */
static size_t
mapping (void *mem)
{
  return offset (mem) + malloc_usable_size (mem) + 24;
}

/* free must release even the pages malloc could not cut off.  Check the
   kernel's count independently of the chunk header and malloc's counters.  */
static void
cut_failure (void)
{
  if (!boundary)
    return;
  size_t n = 2 * huge;
  size_t base = mapped_bytes ();
  for (unsigned ends = PREFIX; ends <= (PREFIX | SUFFIX); ends++)
    for (int grow = 0; grow <= 1; grow++)
      {
	refused = 0;
	refuse = ends;
	errno = 0;
	unsigned char *p = malloc (n);
	int err = errno;
	refuse = 0;
	CHECK (p != NULL);
	if (refused != ends)
	  FAIL ("wanted failure %u, got %u, %zu mapped blocks", ends, refused,
		mallinfo2 ().hblks);
	if (err != 0)
	  FAIL ("failure %u left errno %d", ends, err);
	CHECK (malloc_usable_size (p) >= n);
	size_t bytes = mapping (p);
	CHECK (mapped_bytes () == base + bytes);
	struct mallinfo2 m = mallinfo2 ();
	CHECK (m.hblks == 1 && m.hblkhd == bytes);
	if (grow)
	  {
	    p[0] = p[n - 1] = 1;
	    p = realloc (p, 3 * huge);
	    CHECK (p != NULL && p[0] == 1 && p[n - 1] == 1);
	    CHECK (mapped_bytes () == base + mapping (p));
	  }
	free (p);
	CHECK (mapped_bytes () == base && mallinfo2 ().hblkhd == 0);
      }
}

/* How far the start of a mapping is before the last page in front of a
   boundary.  */
static size_t
before_boundary (void *mem)
{
  return -((uintptr_t) mem - 16 - offset (mem) + page) % huge;
}

/* MEM is a new block of BYTES.  From 2 MiB on it starts at another place than
   others, in at most 1/64 more, and with whole huge pages these are after one
   page.  */
static void
check_place (void *mem, size_t bytes)
{
  CHECK (mem != NULL);
  size_t need = whole (bytes) != 0 ? whole (bytes) : pages (bytes);
  size_t place = malloc_usable_size (mem) + 24 - need;
  if (place > (need < 2 << 20 ? 0 : need / 64) || place % (9 * 64) != 0)
    FAIL ("a block of %zu bytes has %zu, %zu in front", bytes,
	  malloc_usable_size (mem), place);
  size_t front = (place + page - 1) & -page;
  if (offset (mem) != front - place || ((uintptr_t) mem - 16 + place) % page != 0)
    FAIL ("a block of %zu bytes is %zu bytes after the start", bytes,
	  offset (mem));
  if (whole (bytes) != 0 && before_boundary (mem) != front % huge)
    FAIL ("a block of %zu bytes is %zu bytes after the boundary", bytes,
	  (uintptr_t) mem % huge);
  /* All of it is mapped.  */
  ((volatile char *) mem)[malloc_usable_size (mem) - 1];
}

static size_t
sizes (int i)
{
  const size_t s[] = { huge - 64, huge, huge + page - 24, huge + page - 23,
		       huge + huge / 4, huge + huge / 2,
		       huge + huge / 2 + page, 2 * huge - 64, 2 * huge,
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
      ((char *) a)[malloc_usable_size (a) - 1] = 1;
      free (a);
      void *c = calloc (1, sizes (i));
      check_place (c, sizes (i));
      for (size_t j = 0; j < sizes (i); j += page / 2)
	CHECK (((char *) c)[j] == 0);
      free (c);
      free (b);
      char *d = memalign (64, sizes (i));
      CHECK (d != NULL && (uintptr_t) d % 64 == 0);
      d[0] = d[sizes (i) - 1] = 3;
      d = realloc (d, sizes (i) + huge);
      CHECK (d != NULL && d[0] == 3 && d[sizes (i) - 1] == 3);
      d[sizes (i) + huge - 1] = 3;
      d = realloc (d, sizes (i) / 2);
      CHECK (d != NULL && d[0] == 3);
      d[sizes (i) / 2 - 1] = 3;
      free (d);
    }
  return arg;
}

static void
again (void)
{
  /* The first call brings what the process needs itself.  */
  places (NULL);
  size_t before = mapped_bytes ();
  struct mallinfo2 m = mallinfo2 ();
  CHECK (m.hblks == 0 && m.hblkhd == 0);
  for (int i = 0; i < 20; i++)
    places (NULL);
  /* One page of each block would be more.  */
  if (mapped_bytes () > before + 100 * page)
    FAIL ("%zu bytes more are mapped", mapped_bytes () - before);

  void *p = malloc (3 * huge - huge / 4);
  m = mallinfo2 ();
  check_place (p, 3 * huge - huge / 4);
  CHECK (m.hblks == 1 && m.hblkhd == mapping (p));
  free (p);
  m = mallinfo2 ();
  CHECK (m.hblks == 0 && m.hblkhd == 0);
}

/* The byte I of a block, never what a new page has.  */
static unsigned char
content (size_t i)
{
  return i / 1000 % 255 + 1;
}

/* realloc maps as much as is needed, or leaves the block as it is if malloc
   would have mapped as much for the new size.  */
static void
resize (void)
{
  const size_t to[] = { huge + huge / 4, huge + huge / 2 + huge / 4, 3 * huge,
			3 * huge - huge / 4, 2 * huge + huge / 4, 2 * huge,
			huge / 2 + huge / 4, 3 * huge, 0 };
  unsigned char *p;
  /* With different places.  */
  for (int k = 0; k < 8; k++)
    {
      size_t n = 3 * huge - huge / 4;
      p = malloc (n);
      check_place (p, n);
      if (boundary)
	{
	  uintptr_t old_addr = (uintptr_t) address_of (p);
	  p = realloc (p, n + huge / 8);
	  CHECK ((uintptr_t) p == old_addr);
	  check_place (p, n + huge / 8);
	}
      p[0] = p[n - 1] = k + 1;
      p = realloc (p, 5 * huge);
      CHECK (p != NULL && malloc_usable_size (p) >= 5 * huge);
      CHECK (p[0] == k + 1 && p[n - 1] == k + 1);
      p[5 * huge - 1] = 1;
      p = realloc (p, huge / 2);
      CHECK (p != NULL && p[0] == k + 1);
      p[malloc_usable_size (p) - 1] = 1;
      free (p);
    }
  CHECK (mallinfo2 ().hblkhd == 0);
  for (size_t a = 32; a <= 4 * huge; a *= 2)
    for (int k = 0; k < 8; k++)
      {
	size_t n = 3 * huge - huge / 4;
	p = memalign (a, n);
	CHECK (p != NULL && (uintptr_t) p % a == 0
	       && malloc_usable_size (p) >= n);
	p[0] = p[n - 1] = k + 1;
	/* Also as much more as memalign had to ask for.  */
	size_t more = k % 2 != 0 ? huge : k % 4 != 0 ? a : 0;
	if (more != 0)
	  {
	    p = realloc (p, n + more);
	    CHECK (p != NULL);
	    if (malloc_usable_size (p) < n + more)
	      FAIL ("%zu bytes, and not %zu", malloc_usable_size (p),
		    n + more);
	    CHECK (p[0] == k + 1 && p[n - 1] == k + 1);
	    p[n + more - 1] = 1;
	    p = realloc (p, n);
	    CHECK (p != NULL && p[0] == k + 1 && p[n - 1] == k + 1);
	  }
	free (p);
      }
  CHECK (mallinfo2 ().hblkhd == 0);
  size_t old = to[0];
  p = malloc (old);
  check_place (p, old);
  for (int k = 0; to[k] != 0; k++)
    {
      size_t n = to[k], mapped = mapping (p), need = pages_at (n, offset (p));
      size_t max_front = (whole (n) / 64 + page - 1) & -page;
      bool same = whole (n) != 0 && need <= mapped
		  && mapped <= whole (n) + max_front
		  && whole (n) == mapped - before_boundary (p);
      if (!same)
	mapped = need;
      for (size_t i = 0; i < old; i += 1000)
	p[i] = content (i);
      uintptr_t old_addr = (uintptr_t) address_of (p);
      p = realloc (p, n);
      CHECK (p != NULL);
      CHECK (!same || (uintptr_t) p == old_addr);
      for (size_t i = 0; i < old && i < n; i += 1000)
	CHECK (p[i] == content (i));
      if (mapping (p) != mapped)
	FAIL ("step %d: %zu bytes, and not %zu", k, mapping (p), mapped);
      p[malloc_usable_size (p) - 1] = 1;
      struct mallinfo2 m = mallinfo2 ();
      CHECK (m.hblks == 1 && m.hblkhd == mapped);
      old = n;
    }
  p = realloc (p, 100);
  CHECK (p != NULL && p[0] == content (0));
  free (p);
  for (size_t a = 32; a <= 4 * huge; a *= 2)
    {
      size_t n = huge + huge / 4;
      p = memalign (a, n);
      CHECK (p != NULL && (uintptr_t) p % a == 0
	     && malloc_usable_size (p) >= n);
      p[0] = p[malloc_usable_size (p) - 1] = 1;
      free (p);
    }
  struct mallinfo2 m = mallinfo2 ();
  CHECK (m.hblks == 0 && m.hblkhd == 0);
}

/* The first allocation is too small to round up.  If its mapping happens
   to end on a huge page boundary, the first MiB is still data, not padding.  */
static void
shrink_at_boundary (void)
{
  aligned_end = true;
  unsigned char *p = malloc (huge + huge / 2);
  aligned_end = false;
  CHECK (p != NULL && mallinfo2 ().hblks == 1);
  size_t need = pages_at (huge, offset (p));
  CHECK (mapping (p) > need);
  p[huge - 1] = 7;
  p = realloc (p, huge);
  CHECK (p != NULL && p[huge - 1] == 7);
  CHECK (mapping (p) == need && mallinfo2 ().hblkhd == need);
  free (p);

  /* Without huge pages an ordinary mapping can look exactly like one
     for whole huge pages.  Shrinking it must still release the tail.  */
  if (!boundary)
    {
      size_t n = 2 * huge - huge / 4;
      aligned_end = true;
      p = malloc (2 * huge);
      aligned_end = false;
      CHECK (p != NULL && mallinfo2 ().hblks == 1);
      need = pages_at (n, offset (p));
      p = realloc (p, n);
      CHECK (p != NULL && mapping (p) == need);
      free (p);
    }
  else
    {
      /* Growing a block still maps only what was requested, even if
	 a fresh malloc would round up its last huge page.  */
      size_t n = 3 * huge - huge / 4;
      p = malloc (2 * huge);
      CHECK (p != NULL && mallinfo2 ().hblks == 1);
      need = pages_at (n, offset (p));
      p = realloc (p, n);
      CHECK (p != NULL && mapping (p) == need);
      free (p);
    }
}

/* A small remainder of a mapping can fit in a tcache bin even though
   the whole page cannot.  Exercise different positions within a page.  */
static void
shrink_to_small (void)
{
  for (size_t i = 0; i < page / 64; i++)
    {
      unsigned char *p = malloc (2 * huge);
      CHECK (p != NULL && mallinfo2 ().hblks == 1);
      p[99] = 7;
      p = realloc (p, 100);
      CHECK (p != NULL && p[99] == 7);
      free (p);
      struct mallinfo2 m = mallinfo2 ();
      CHECK (m.hblks == 0 && m.hblkhd == 0);
    }
}

/* A block that has no huge page, but as many pages as there are in front of the
   last one before a boundary, still grows.  */
static void
grow_at_end (void)
{
  size_t n = huge / 2;
  at_end = true;
  unsigned char *p = malloc (n);
  CHECK (p != NULL && before_boundary (p) == pages (n));
  p[n - 1] = 1;
  p = realloc (p, n + n / 2);
  CHECK (p != NULL && p[n - 1] == 1);
  if (malloc_usable_size (p) < n + n / 2)
    FAIL ("%zu bytes, and not %zu", malloc_usable_size (p), n + n / 2);
  p[n + n / 2 - 1] = 1;
  at_end = false;
  free (p);
}

/* The process can map MORE bytes from now on.  */
static void
room (size_t more)
{
  struct rlimit l = { mapped_bytes () + more, mapped_bytes () + more };
  CHECK (setrlimit (RLIMIT_AS, &l) == 0);
}

/* There is room for the block, but not for a search for the boundary, and not
   for all of the last huge page, or not even for a page in front.  */
static void
little_room_for (size_t n, size_t more)
{
  room (more);
  errno = 0;
  char *p = malloc (n);
  if (p == NULL)
    FAIL ("no block of %zu bytes, though there is room", n);
  CHECK (errno == 0 && malloc_usable_size (p) >= n);
  if (boundary || more == pages (n))
    CHECK (mapping (p) == pages (n) && offset (p) == 0);
  /* It does not come from the heap.  */
  CHECK (mallinfo2 ().hblks == 1);
  p[0] = p[n - 1] = 1;
  CHECK (malloc (n) == NULL && errno == ENOMEM);
  free (p);
  p = malloc (n);
  CHECK (p != NULL && mallinfo2 ().hblks == 1);
  free (p);
}

static void
little_room (void)
{
  size_t n = 2 * huge - huge / 4;
  little_room_for (n, n + huge / 8);
  for (int i = 0; i < 3; i++)
    little_room_for (n, pages (n));
}

static void
little_room_to_grow (void)
{
  size_t n = huge + huge / 4;
  unsigned char *p = malloc (n);
  check_place (p, n);
  p[n - 1] = 1;
  room (huge / 2 + huge / 8);
  p = realloc (p, n + huge / 2);
  if (p == NULL)
    FAIL ("no %zu bytes more, though there is room", huge / 2);
  CHECK (p[n - 1] == 1);
  free (p);
}

/* Blocks that a program gets one after the other start at different places, also
   of a page, so that the same parts of them have different places in caches.  */
static void
different (void)
{
  static void *p[8];
  for (int i = 0; i < 8; i++)
    {
      CHECK ((p[i] = malloc (2 * huge)) != NULL);
      check_place (p[i], 2 * huge);
      for (int j = 0; j < i; j++)
	if (((uintptr_t) p[i] - (uintptr_t) p[j]) % page == 0)
	  FAIL ("blocks %d and %d start at the same place", j, i);
    }
  for (int i = 0; i < 8; i++)
    free (p[i]);
}

/* With half as many blocks as may be mapped, the others are not at boundaries, so
   that they can lie next to each other.  */
static void
many (void)
{
  static void *p[8];
  size_t n = 2 * huge;
  int at = 0;
  CHECK (mallopt (M_MMAP_MAX, 8) == 1);
  for (int i = 0; i < 8; i++)
    {
      CHECK ((p[i] = malloc (n)) != NULL);
      if (i < 4)
	check_place (p[i], n);
      else
	{
	  size_t front = (malloc_usable_size (p[i]) + 24 - pages (n) + page - 1)
			 & -page;
	  at += before_boundary (p[i]) == front % huge;
	}
    }
  /* One can be there by chance.  */
  if (at > 1)
    FAIL ("%d more blocks are at a boundary", at);
  CHECK (mallinfo2 ().hblks == 8);
  for (int i = 0; i < 8; i++)
    free (p[i]);
  p[0] = malloc (n);
  check_place (p[0], n);
  free (p[0]);
}

/* What the program does not write is not in memory, except the first page.  */
static void
not_written (void)
{
  static void *p[8];
  size_t before = in_memory ();
  for (int i = 0; i < 8; i++)
    CHECK ((p[i] = malloc (2 * huge)) != NULL);
  size_t more = in_memory () - before;
  if (more > huge)
    FAIL ("%zu bytes are in memory for 8 blocks", more);
  for (int i = 0; i < 8; i++)
    free (p[i]);
}

/* Nor is more than a small part of the memory that the block does not need.  */
static void
memory (void)
{
  const struct { size_t align, n; } s[] = { { 16, 2 * huge + huge / 4 },
					    { 16, 2 * huge },
					    { huge, huge }, { huge, 2 * huge } };
  for (int i = 0; i < 4; i++)
    {
      size_t n = s[i].n, before = in_memory ();
      char *p = memalign (s[i].align, n);
      CHECK (p != NULL);
      memset (p, 1, n);
      size_t more = in_memory () - before;
      if (more > n + huge / 8 + 32 * page)
	FAIL ("%zu bytes are in memory for %zu, aligned to %zu", more, n,
	      s[i].align);
      free (p);
      if (in_memory () > before + huge / 8 + 32 * page)
	FAIL ("%zu bytes stay in memory", in_memory () - before);
    }
}

/* After a block of up to 32 MiB was freed, the next one is not mapped again,
   also if whole huge pages would be more than that.  Each size in a process of its
   own: what the heap keeps of one can be enough for the other.  */
static void
learn_from (size_t n)
{
  void *p = malloc (n);
  CHECK (p != NULL && mallinfo2 ().hblks == 1);
  free (p);
  p = malloc (n);
  CHECK (p != NULL);
  if (mallinfo2 ().hblks != 0)
    FAIL ("a block of %zu bytes is mapped again", n);
  free (p);
}

static void
learn (void)
{
  learn_from (3840 * 2160 * 4);
}

static void
learn_at_limit (void)
{
  learn_from ((32 << 20) - 64);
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
  pthread_t t[4];
  for (int i = 0; i < 4; i++)
    CHECK (pthread_create (&t[i], NULL, thread, NULL) == 0);
  for (int i = 0; i < 4; i++)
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
  huge = 2 << 20;
  /* Without stdio, which needs blocks itself: with a heap that has memory left,
     not all blocks of the parts would be mapped.  */
  char mode[64] = "";
  int fd = open ("/sys/kernel/mm/transparent_hugepage/enabled", O_RDONLY);
  if (fd >= 0)
    {
      CHECK (read (fd, mode, sizeof mode - 1) > 0);
      close (fd);
    }
  bool asks = tunables != NULL && strstr (tunables, "hugetlb=1") != NULL;
  bool off = tunables != NULL && strstr (tunables, "hugetlb=0") != NULL;
  boundary = !off && page == 4096
	     && (strstr (mode, "[always]") != NULL
		 || (asks && strstr (mode, "[madvise]") != NULL));
  dprintf (STDOUT_FILENO, "blocks are %sat the boundaries of huge pages\n",
	   boundary ? "" : "not ");
  /* The parts map up to 40 huge pages at once, though they write less.  */
  void *mapping = malloc (40 * huge);
  if (mapping == NULL)
    UNSUPPORTED ("there is too little memory");
  free (mapping);
  const struct { const char *name; void (*run) (void); bool shift; } parts[] = {
    { "again", again, false }, { "again, shifted", again, true },
    { "resize", resize, false }, { "resize, shifted", resize, true },
    { "little_room", little_room, false },
    { "little_room_to_grow", little_room_to_grow, false },
    { "not_written", not_written, false }, { "memory", memory, false },
    { "threads", threads, false }, { "threads, shifted", threads, true },
    { "learn", learn, false }, { "learn_at_limit", learn_at_limit, false },
    { "different", different, false },
    { "cut_failure", cut_failure, false },
    { "shrink_at_boundary", shrink_at_boundary, false },
    { "shrink_to_small", shrink_to_small, false },
    { "grow_at_end", grow_at_end, false }, { "many", many, false },
  };
  int failed = 0, skipped = 0;
  for (size_t i = 0; i < sizeof parts / sizeof parts[0]; i++)
    {
      int status;
      fflush (stdout);
      pid_t pid = fork ();
      CHECK (pid >= 0);
      if (pid == 0)
	{
	  shift = parts[i].shift;
	  /* So that all of them have mappings of their own.  */
	  if (parts[i].run != learn && parts[i].run != learn_at_limit)
	    CHECK (mallopt (M_MMAP_THRESHOLD, 1 << 20) == 1);
	  /* hugetlb=0 turns off the allocator's requests, not an 'always'
	     kernel.  The two physical-memory checks also need the latter
	     off.  Leave it on for every layout and realloc check.  */
	  if (off && strstr (mode, "[always]") != NULL
	      && (parts[i].run == memory || parts[i].run == not_written))
	    CHECK (prctl (PR_SET_THP_DISABLE, 1, 0, 0, 0) == 0);
	  parts[i].run ();
	  exit (0);
	}
      CHECK (waitpid (pid, &status, 0) == pid);
      if (WIFEXITED (status) && WEXITSTATUS (status) == 77)
	skipped = 1;
      else if (status != 0)
	{
	  printf ("%s has status %d\n", parts[i].name, status);
	  failed = 1;
	}
    }
  return failed ? 1 : skipped ? 77 : 0;
}

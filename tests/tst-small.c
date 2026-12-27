/* Blocks of up to 64 KiB: contents, alignment, resizing, errors, statistics,
   lack of memory, threads that free the blocks of others and end, and fork.
   tst-small SEED SECONDS runs the part with threads for longer.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

/* The tests write to all bytes that malloc_usable_size reports.  */
#undef _FORTIFY_SOURCE
#include "test.h"
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/sysinfo.h>
#include <sys/time.h>
#include <sys/wait.h>
#include <time.h>

enum { SMALL = 65536, THREADS = 6, SLOTS = 6000, ROUNDS = 40 };
static size_t most_slots = SLOTS;	/* That a thread uses.  */

static uint64_t
next (uint64_t *x)
{
  *x ^= *x << 13;
  *x ^= *x >> 7;
  *x ^= *x << 17;
  return *x;
}

static double
now (void)
{
  struct timespec t;
  clock_gettime (CLOCK_MONOTONIC, &t);
  return t.tv_sec + t.tv_nsec * 1e-9;
}

/* A block starts with its size, and the bytes after that depend on its
   address and size, so that one that overlaps another one is found.  */
static unsigned char
mark (void *p, size_t n)
{
  return ((uintptr_t) p >> 4) * 31 + n * 7 + 1;
}

static void
fill (void *p, size_t n)
{
  memset (p, mark (p, n), n);
  if (n >= sizeof n)
    memcpy (p, &n, sizeof n);
}

static void
check (void *p, size_t n)
{
  unsigned char *b = p, c = mark (p, n);
  size_t i = 0;
  if (n >= sizeof n)
    {
      size_t m;
      memcpy (&m, p, sizeof m);
      if (m != n)
	FAIL ("%p: size %zu instead of %zu", p, m, n);
      i = sizeof n;
    }
  for (; i < n; i++)
    if (b[i] != c)
      FAIL ("%p[%zu] of %zu is %#x instead of %#x", p, i, n, b[i], c);
}

static size_t
some_size (uint64_t *x)
{
  uint64_t r = next (x) >> 8;
  switch (r % 16)
    {
    case 0:
      return 1 + (r >> 8) % (4 * SMALL);
    case 1:
    case 2:
      return 1 + (r >> 8) % SMALL;
    case 3:
    case 4:
    case 5:
      return 1 + (r >> 8) % 1024;
    default:
      return 1 + (r >> 8) % 128;
    }
}

/* Memory for packs, slabs and the table is mapped in pieces of 512 KiB.  Count
   these, or let that fail.  Needs --export-dynamic.  */
enum { META = 512 << 10 };
static volatile bool no_meta;
static volatile int metas;			/* How many there are.  */

void *
mmap (void *a, size_t n, int prot, int flags, int fd, off_t offset)
{
  if (no_meta && n == META)
    {
      errno = ENOMEM;
      return MAP_FAILED;
    }
  if (n == META)
    __atomic_add_fetch (&metas, 1, __ATOMIC_RELAXED);
  return (void *) syscall (SYS_mmap, a, n, prot, flags, fd, offset);
}

/* These fail if a test wants it.  */
/* Volatile, since the compiler does not expect malloc to use them.  */
static volatile bool no_madvise, no_mremap;

int
madvise (void *a, size_t n, int advice)
{
  if (no_madvise)
    {
      errno = EAGAIN;
      return -1;
    }
  return syscall (SYS_madvise, a, n, advice);
}

void *
mremap (void *a, size_t old, size_t new, int flags, ...)
{
  if (no_mremap)
    {
      errno = ENOMEM;
      return MAP_FAILED;
    }
  return (void *) syscall (SYS_mremap, a, old, new, flags);
}

static size_t
address_space (size_t *resident)
{
  size_t pages = 0, present = 0;
  FILE *f = fopen ("/proc/self/statm", "r");
  CHECK (f != NULL && fscanf (f, "%zu %zu", &pages, &present) == 2);
  fclose (f);
  if (resident != NULL)
    *resident = present * getpagesize ();
  return pages * getpagesize ();
}

/* Allocate and free one block of each size that there is.  */
static void *
one_of_each (void *arg)
{
  for (size_t n = 1; n <= SMALL; )
    {
      void *p = xmalloc (n);
      n = malloc_usable_size (p) + 1;
      free (p);
    }
  return arg;
}

/* All sizes would need 2 GiB.  From 16 KiB on, only those next to the sizes that
   blocks have.  */
static bool
try_size (size_t n)
{
  return n <= 16384 || n % 2048 <= 1 || n > SMALL;
}

static void
test_sizes (void)
{
  static void *p[SMALL + 100];
  for (int round = 0; round < 3; round++)
    {
      for (size_t n = 1; n < SMALL + 100; n++)
	{
	  if (!try_size (n))
	    continue;
	  errno = 1234;
	  p[n] = xmalloc (n);
	  CHECK (errno == 1234);
	  CHECK ((uintptr_t) p[n] % 16 == 0);
	  CHECK (malloc_usable_size (p[n]) >= n);
	  /* Steps of 16 up to 128, then 8 sizes up to each power of 2.  */
	  size_t step = n <= 128 ? 16 : 1UL << (60 - __builtin_clzl (n - 1));
	  CHECK (n > SMALL
		 || malloc_usable_size (p[n]) == (n + step - 1) / step * step);
	  fill (p[n], n);
	}
      for (size_t n = 1; n < SMALL + 100; n++)
	{
	  size_t i = (n * 7919) % (SMALL + 99) + 1;
	  if (!try_size (i))
	    continue;
	  check (p[i], i);
	  errno = 1234;
	  free (p[i]);
	  CHECK (errno == 1234);
	}
    }
}

static void
test_aligned (void)
{
  uint64_t x = 88172645463325252;
  for (size_t a = 1; a <= 65536; a *= 2)
    for (int round = 0; round < 300; round++)
      {
	void *p[4];
	size_t n[4];
	for (int i = 0; i < 4; i++)
	  {
	    n[i] = some_size (&x);
	    if (i == 0)
	      p[i] = memalign (a, n[i]);
	    else if (i == 1)
	      p[i] = aligned_alloc (a, n[i]);
	    else if (posix_memalign (&p[i], a < 8 ? 8 : a, n[i]) != 0)
	      p[i] = NULL;
	    CHECK (p[i] != NULL && (uintptr_t) p[i] % a == 0);
	    CHECK (malloc_usable_size (p[i]) >= n[i]);
	    fill (p[i], n[i]);
	  }
	for (int i = 0; i < 4; i++)
	  {
	    check (p[i], n[i]);
	    free (p[i]);
	  }
      }
  void *p = &x;
  CHECK (posix_memalign (&p, 24, 100) == EINVAL && p == &x);
  CHECK (posix_memalign (&p, 4, 100) == EINVAL && p == &x);
  CHECK (posix_memalign (&p, 0, 100) == EINVAL && p == &x);
  errno = 0;
  CHECK (aligned_alloc (24, 100) == NULL && errno == EINVAL);
  CHECK ((p = memalign (24, 100)) != NULL && (uintptr_t) p % 32 == 0);
  free (p);
  CHECK ((p = memalign (0, 100)) != NULL);
  free (p);
  CHECK ((p = memalign (64, 0)) != NULL && (uintptr_t) p % 64 == 0);
  free (p);
}

static void *
test_calloc (void *arg)
{
  uint64_t x = 362436069362436069;
  for (int round = 0; round < 20000; round++)
    {
      size_t n = some_size (&x);
      unsigned char *p = calloc (round % 2 ? 1 : n, round % 2 ? n : 1);
      CHECK (p != NULL);
      for (size_t i = 0; i < malloc_usable_size (p); i++)
	if (p[i] != 0)
	  FAIL ("calloc: byte %zu of %zu is %#x", i, n, p[i]);
      memset (p, 0xff, malloc_usable_size (p));
      free (p);
    }
  volatile size_t large = SIZE_MAX / 8 + 2;
  errno = 0;
  CHECK (calloc (large, 8) == NULL && errno == ENOMEM);
  void *p = calloc (0, 8), *q = calloc (0, 8);
  CHECK (p != NULL && q != NULL && p != q);
  free (p);
  free (q);

  /* The heap grows and shrinks.  */
  enum { N = 100, BYTES = 100000 };
  for (int round = 0; round < 10; round++)
    {
      unsigned char *b[N];
      for (int i = 0; i < N; i++)
	{
	  CHECK ((b[i] = calloc (BYTES - round * 1000, 1)) != NULL);
	  for (int j = 0; j < BYTES - round * 1000; j++)
	    CHECK (b[i][j] == 0);
	  if (i % 2 == 0)
	    memset (b[i], 0xff, BYTES - round * 1000);
	}
      for (int i = 0; i < N; i++)
	free (b[i]);
      if (round % 3 == 0)
	malloc_trim (0);
    }
  return arg;
}

static void
test_realloc (void)
{
  uint64_t x = 521288629521288629;
  unsigned char *p = NULL;
  size_t old = 0;
  for (int round = 0; round < 100000; round++)
    {
      size_t n = some_size (&x);
      p = realloc (p, n);
      CHECK (p != NULL && malloc_usable_size (p) >= n);
      for (size_t i = 0; i < old && i < n; i++)
	if (p[i] != (unsigned char) (old + i * 13))
	  FAIL ("realloc from %zu to %zu: byte %zu differs", old, n, i);
      for (size_t i = 0; i < n; i++)
	p[i] = n + i * 13;
      old = n;
    }
  volatile size_t huge = SIZE_MAX / 2;
  errno = 0;
  CHECK (realloc (p, huge) == NULL && errno == ENOMEM);
  CHECK (p[0] == (unsigned char) old);
  free (p);
  p = xmalloc (100);
  CHECK (realloc (p, 0) == NULL);
}

/* The program must abort in F, which gives the memory back at its end.  */
static void
must_abort (void (*f) (void), const char *name, const char *message)
{
  int fd[2];
  char text[200];
  fflush (NULL);
  CHECK (pipe (fd) == 0);
  pid_t pid = fork ();
  CHECK (pid >= 0);
  if (pid == 0)
    {
      struct rlimit none = { 0, 0 };
      setrlimit (RLIMIT_CORE, &none);
      alarm (60);
      dup2 (fd[1], STDERR_FILENO);
      f ();
      malloc_trim (0);
      _exit (0);
    }
  int status;
  close (fd[1]);
  CHECK (waitpid (pid, &status, 0) == pid);
  ssize_t n = read (fd[0], text, sizeof text - 1);
  close (fd[0]);
  text[n > 0 ? n : 0] = '\0';
  if (!WIFSIGNALED (status) || WTERMSIG (status) != SIGABRT
      || strstr (text, message) == NULL)
    FAIL ("%s was not found (status %#x): %s", name, status, text);
}

static void
twice_at_once (void)
{
  void *volatile p = xmalloc (100);
  free (p);
  free (p);
  /* This is found at once, not only when the memory is given back.  */
  _exit (0);
}

static void
twice_later (void)
{
  void *volatile p = xmalloc (100);
  void *volatile q = xmalloc (100);
  /* Something close stays in use.  */
  for (int i = 0; i < 1000; i++)
    CHECK (xmalloc (100) != NULL);
  free (p);
  free (q);
  free (p);
}

static void
inside (void)
{
  char *volatile p = xmalloc (100);
  free (p + 16);
}

/* The error is reported although the thread is to be cancelled.  */
static void *
cancelled (void *arg)
{
  CHECK (pthread_cancel (pthread_self ()) == 0);
  twice_at_once ();
  return arg;
}

static void
twice_cancelled (void)
{
  pthread_t t;
  CHECK (pthread_create (&t, NULL, cancelled, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
}

/* In the slab of a block, but malloc has never returned it.  */
static void
never_used (void)
{
  malloc_trim (0);
  char *volatile p = xmalloc (100);
  free (p + 500 * malloc_usable_size (p));
}

/* Before the first block of the slab of a block, which is the first one.  */
static void
before_first (void)
{
  malloc_trim (0);
  char *volatile p = xmalloc (SMALL);
  free (p - 1024);
}

/* Blocks of all sizes and their number.  Everything that was freed has to be
   free in the statistics, and most of it can be given back.  */
static void
test_statistics (void)
{
  enum { N = 200000 };
  void **p = xmalloc (N * sizeof *p);
  uint64_t x = 7;
  malloc_trim (0);
  struct mallinfo2 before = mallinfo2 ();
  size_t bytes = 0;
  for (int i = 0; i < N; i++)
    {
      size_t n = 1 + next (&x) % (i % 64 != 0 ? 1000 : SMALL);
      p[i] = xmalloc (n);
      bytes += malloc_usable_size (p[i]);
    }
  struct mallinfo2 full = mallinfo2 ();
  CHECK (full.uordblks - before.uordblks >= bytes);
  CHECK (full.uordblks - before.uordblks < bytes + bytes / 8);
  CHECK (full.arena >= full.uordblks);
  for (int i = 0; i < N; i++)
    free (p[i]);
  malloc_trim (0);
  struct mallinfo2 after = mallinfo2 ();
  if (after.uordblks > before.uordblks + 100000
      || before.uordblks > after.uordblks + 100000)
    FAIL ("in use: %zu before and %zu after", before.uordblks, after.uordblks);
  if (after.arena > before.arena + bytes / 4)
    FAIL ("the heap has %zu bytes before and %zu after", before.arena,
	  after.arena);
  free (p);

  /* malloc_trim loses nothing.  */
  for (int round = 0; round < 50; round++)
    {
      one_of_each (NULL);
      malloc_trim (0);
      if (round == 0)
	before = mallinfo2 ();
    }
  after = mallinfo2 ();
  if (after.arena > before.arena + (8 << 20))
    FAIL ("malloc_trim: the heap grew from %zu to %zu", before.arena,
	  after.arena);

  /* Large blocks still have a mapping of their own.  */
  void *large = xmalloc (after.fordblks + (64 << 20));
  CHECK (mallinfo2 ().hblks == after.hblks + 1);
  free (large);
}

/* malloc_trim gives free pages back also if blocks close to them are used.  */
static void
test_trim_pages (void)
{
  enum { N = 160000, SIZE = 200 };
  static void *p[N];
  /* One block in 5 pages stays.  */
  const int KEEP = 5 * getpagesize () / SIZE;
  size_t full, after;
  for (int i = 0; i < N; i++)
    fill (p[i] = xmalloc (SIZE), SIZE);
  address_space (&full);
  for (int i = 0; i < N; i++)
    if (i % KEEP != 0)
      free (p[i]);
  malloc_trim (0);
  address_space (&after);
  /* Reserved huge pages (glibc.malloc.hugetlb=2) are not counted as resident,
     so there is nothing to compare.  All other blocks were just written.  */
  if (full >= (size_t) N * SIZE && after + (size_t) N * SIZE / 2 > full)
    FAIL ("%zu bytes are resident before and %zu after", full, after);
  for (int i = 0; i < N; i += KEEP)
    {
      check (p[i], SIZE);
      free (p[i]);
    }
}

/* What was freed at one size is there for another one, also without
   malloc_trim.  */
static void
test_reuse (void)
{
  enum { BYTES = 48 << 20 };
  static const size_t sizes[] = { 100, 300, 1000, 3000 };
  void **p = xmalloc (BYTES / 100 * sizeof *p);
  malloc_trim (0);
  size_t before = mallinfo2 ().arena;
  for (int s = 0; s < 4; s++)
    {
      size_t count = BYTES / sizes[s];
      for (size_t i = 0; i < count; i++)
	p[i] = xmalloc (sizes[s]);
      for (size_t i = 0; i < count; i++)
	free (p[i]);
    }
  size_t after = mallinfo2 ().arena;
  if (after > before + 2 * BYTES)
    FAIL ("the heap grew from %zu to %zu", before, after);
  free (p);
}

/* A signal can arrive in fork, between the fork handlers.  In a program with
   one thread, its handler can allocate and fork then, and it can also fork in
   malloc_trim.  */
static volatile sig_atomic_t in_fork, in_fork_hits, in_trim, in_trim_hits;

/* As waitpid for PID, which must have ended well.  */
static void
wait_for (pid_t pid)
{
  int status, r;
  CHECK (pid > 0);
  while ((r = waitpid (pid, &status, 0)) < 0 && errno == EINTR)
    ;
  CHECK (r == pid && status == 0);
}

static void
on_timer (int unused)
{
  void *p[200];
  int err = errno;
  (void) unused;
  if (!in_fork && !in_trim)
    return;
  if (in_fork)
    {
      in_fork_hits++;
      for (int i = 0; i < 200; i++)
	fill (p[i] = xmalloc (i * 80 + 1), i * 80 + 1);
      for (int i = 0; i < 200; i++)
	{
	  check (p[i], i * 80 + 1);
	  free (p[i]);
	}
    }
  else
    in_trim_hits++;
  pid_t pid = fork ();
  if (pid == 0)
    _exit (0);
  wait_for (pid);
  errno = err;
}

static void
test_signal (void)
{
  struct sigaction act = { .sa_handler = on_timer, .sa_flags = SA_RESTART };
  /* A process of its own, which can hang.  */
  pid_t test = fork ();
  CHECK (test >= 0);
  if (test == 0)
    {
      /* Not in this process, where alarm has to end a test that hangs.  */
      CHECK (sigaction (SIGALRM, &act, NULL) == 0);
      for (int i = 0; i < 3000 && in_fork_hits < 100; i++)
	{
	  /* One signal each time.  With an interval, a slow handler would
	     leave no time for the program.  */
	  struct itimerval once = { { 0, 0 }, { 0, 1 + i % 300 } };
	  in_fork = 1;
	  CHECK (setitimer (ITIMER_REAL, &once, NULL) == 0);
	  pid_t pid = fork ();
	  if (pid == 0)
	    _exit (0);
	  in_fork = 0;
	  wait_for (pid);
	}
      for (int i = 0; i < 1000 && in_trim_hits < 20; i++)
	{
	  static void *p[4000];
	  for (int j = 0; j < 4000; j++)
	    fill (p[j] = xmalloc (30000), 30000);
	  for (int j = 0; j < 4000; j++)
	    if (j % 8 != 0)
	      free (p[j]);
	  struct itimerval once = { { 0, 0 }, { 0, 1 + i % 50 * 50 } };
	  in_trim = 1;
	  CHECK (setitimer (ITIMER_REAL, &once, NULL) == 0);
	  malloc_trim (0);
	  in_trim = 0;
	  for (int j = 0; j < 4000; j += 8)
	    free (p[j]);
	}
      CHECK (in_fork_hits > 0 && in_trim_hits > 0);
      _exit (0);
    }
  int status = 0;
  double end = now () + 60;
  while (waitpid (test, &status, WNOHANG) == 0)
    {
      if (now () > end)
	{
	  kill (test, SIGKILL);
	  FAIL ("a signal in fork makes the program hang");
	}
      usleep (1000);
    }
  if (status != 0)
    FAIL ("signals in fork: status %#x", status);
}

/* The thread writes over the size of the top chunk.  An assert of malloc.c
   finds that while the arena is locked.  */
static void *
past_the_end (void *arg)
{
  char *p = xmalloc (SMALL + 4000);
  *(size_t *) (p + malloc_usable_size (p)) = 0x1011;
  free (malloc (100000));
  return arg;
}

static void
in_a_thread (void)
{
  pthread_t t;
  CHECK (pthread_create (&t, NULL, past_the_end, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
}

/* Slabs that are full, with every byte of every block written.  */
static void
test_full (void)
{
  static void *p[16384];
  for (size_t n = 1, size; n <= SMALL; n = size + 1)
    {
      p[0] = xmalloc (n);
      size = malloc_usable_size (p[0]);
      /* At least 4 slabs.  */
      size_t count = (size <= 4096 ? 256 << 10 : 4 << 20) / size;
      for (size_t i = 1; i < count; i++)
	p[i] = xmalloc (size);
      for (size_t i = 0; i < count; i++)
	fill (p[i], size);
      for (int round = 0; round < 3; round++)
	{
	  for (size_t i = round; i < count; i += 3)
	    {
	      check (p[i], size);
	      free (p[i]);
	    }
	  for (size_t i = round; i < count; i += 3)
	    fill (p[i] = xmalloc (size), size);
	}
      for (size_t i = 0; i < count; i++)
	{
	  check (p[i], size);
	  free (p[i]);
	}
    }
}

/* The table has a part for each 2 GiB of addresses.  Use more than 1 GiB, twice,
   and the second time with all slabs 64 KiB further.  tst-small-more makes sure
   that a slab lies across the border.  Only the blocks close to it are
   written.  */
static void
test_border (void)
{
  enum { N = (1 << 30) / SMALL + 1024, CLOSE = 2 << 20 };
  static void *p[N];
  void *shift[32];
  /* Huge pages would make all of it resident.  */
  CHECK (prctl (PR_SET_THP_DISABLE, 1, 0, 0, 0) == 0);
  for (int round = 0; round < 2; round++)
    {
      malloc_trim (0);
      for (int i = 0; i < 32 * round; i++)
	shift[i] = xmalloc (1024);
      for (int i = 0; i < N; i++)
	{
	  p[i] = xmalloc (SMALL);
	  if (((uintptr_t) p[i] + CLOSE) % (1 << 30) < 2 * CLOSE)
	    fill (p[i], SMALL);
	}
      for (int i = 0; i < N; i++)
	{
	  CHECK (malloc_usable_size (p[i]) >= SMALL);
	  if (((uintptr_t) p[i] + CLOSE) % (1 << 30) < 2 * CLOSE)
	    check (p[i], SMALL);
	  free (p[i]);
	}
      for (int i = 0; i < 32 * round; i++)
	free (shift[i]);
    }
  malloc_trim (0);
  CHECK (prctl (PR_SET_THP_DISABLE, 0, 0, 0, 0) == 0);
}

/* A thread that already has blocks when M_PERTURB is set, at most 64 of this
   size.  It can still get those, but not more.  */
static pthread_barrier_t perturb_barrier;

static void *
perturbed (void *arg)
{
  enum { N = 1000 };
  static unsigned char *p[N];
  for (int i = 0; i < N; i++)
    p[i] = memset (xmalloc (2000), 1, 2000);
  for (int i = 0; i < N; i++)
    free (p[i]);
  pthread_barrier_wait (&perturb_barrier);
  /* Now the other thread sets it.  */
  pthread_barrier_wait (&perturb_barrier);
  for (int i = 0; i < N; i++)
    p[i] = xmalloc (2000);
  for (int i = 64; i < N; i++)
    for (int j = 0; j < 2000; j++)
      if (p[i][j] != 0x5a)
	FAIL ("byte %d of block %d is not filled", j, i);
  for (int i = 0; i < N; i++)
    free (p[i]);
  return arg;
}

/* With M_PERTURB, malloc fills these blocks too.  */
static void
test_perturb (void)
{
  pthread_t t;
  CHECK (pthread_barrier_init (&perturb_barrier, NULL, 2) == 0);
  CHECK (pthread_create (&t, NULL, perturbed, NULL) == 0);
  free (xmalloc (2000));
  pthread_barrier_wait (&perturb_barrier);
  CHECK (mallopt (M_PERTURB, 0xa5) == 1);
  pthread_barrier_wait (&perturb_barrier);
  unsigned char *p = xmalloc (2000);
  for (int i = 0; i < 2000; i++)
    CHECK (p[i] == 0x5a);
  free (p);
  CHECK (pthread_join (t, NULL) == 0);
  CHECK (mallopt (M_PERTURB, 0) == 1);
}

/* Use up all memory.  */
static void *
use_all (void *arg)
{
  /* A thread has an arena before the limit is set, which can still grow.  */
  free (xmalloc (100000));
  struct rlimit limit;
  limit.rlim_cur = limit.rlim_max = address_space (NULL) + (40 << 20);
  CHECK (setrlimit (RLIMIT_AS, &limit) == 0);
  void *last = xmalloc (SMALL);
  for (size_t n = arg != NULL ? 256 : 16; n <= SMALL; n *= 4)
    for (int round = 0; round < 3; round++)
      {
	struct block { struct block *next; size_t n; } *list = NULL, *p;
	size_t count = 0;
	errno = 0;
	while ((p = malloc (n)) != NULL)
	  {
	    p->next = list;
	    p->n = count++;
	    list = p;
	  }
	CHECK (errno == ENOMEM);
	if (count * n < 20 << 20)
	  FAIL ("only %zu blocks of %zu", count, n);
	/* A block that cannot get smaller stays as it is.  */
	errno = 1234;
	CHECK (realloc (last, n) == last && errno == 1234);
	for (; list != NULL; list = p)
	  {
	    p = list->next;
	    CHECK (list->n == --count);
	    free (list);
	  }
	malloc_trim (0);
      }
  return NULL;
}

/* With a limit of the address space, malloc fails in the end, and then
   everything still works, in one thread and in a second one.  */
static void
test_limit (void)
{
  for (int second = 0; second < 2; second++)
    {
      pid_t pid = fork ();
      CHECK (pid >= 0);
      if (pid == 0)
	{
	  pthread_t t;
	  alarm (600);
	  if (second)
	    {
	      CHECK (pthread_create (&t, NULL, use_all, (void *) 1) == 0);
	      CHECK (pthread_join (t, NULL) == 0);
	    }
	  else
	    use_all (NULL);
	  _exit (0);
	}
      int status;
      CHECK (waitpid (pid, &status, 0) == pid);
      if (status != 0)
	FAIL ("with little memory: status %#x", status);
    }
}

/* Without memory for packs and slabs, blocks come from malloc.c.  */
enum { TINY = 3 << 20 };

static void *
free_tiny (void *arg)
{
  void **p = arg;
  for (int i = 0; i < TINY; i += 2)
    {
      check (p[i], 16);
      free (p[i]);
    }
  return one_of_each (NULL);
}

static void
test_no_meta (void)
{
  pid_t pid = fork ();
  CHECK (pid >= 0);
  if (pid == 0)
    {
      pthread_t t;
      alarm (600);
      void **p = xmalloc (TINY * sizeof *p);
      no_meta = true;
      for (int i = 0; i < TINY; i++)
	fill (p[i] = xmalloc (16), 16);
      /* A slab has blocks of 16 bytes, and malloc.c has none.  */
      int more = 0;
      while (malloc_usable_size (xmalloc (16)) == 16)
	CHECK (++more < 3 * TINY);
      CHECK (pthread_create (&t, NULL, free_tiny, p) == 0);
      CHECK (pthread_join (t, NULL) == 0);
      for (int i = 1; i < TINY; i += 2)
	{
	  check (p[i], 16);
	  free (p[i]);
	}
      one_of_each (NULL);
      malloc_trim (0);
      no_meta = false;
      one_of_each (NULL);
      _exit (0);
    }
  int status;
  CHECK (waitpid (pid, &status, 0) == pid);
  if (status != 0)
    FAIL ("without memory for packs: status %#x", status);
}

/* Threads.  */

struct slot
{
  void *p;
  size_t n;
};
static struct { void *p; pthread_mutex_t lock; size_t n; } shared[SLOTS];
static pthread_key_t key;
static double seconds = 0.05;
static uint64_t seed = 1;

/* Runs after the thread's blocks have been given back, more than once.  The
   last time it frees a block that the thread allocated before.  */
struct last { size_t left; char room[2000]; };

static void
at_exit (void *arg)
{
  struct last *last = arg;
  void *p[50];
  for (int i = 0; i < 50; i++)
    fill (p[i] = xmalloc (i * 9 + 1), i * 9 + 1);
  for (int i = 0; i < 50; i++)
    {
      check (p[i], i * 9 + 1);
      free (p[i]);
    }
  if (--last->left > 0)
    pthread_setspecific (key, last);
  else
    free (last);
}

static void *
child_work (void *arg)
{
  static __thread struct slot mine[500];
  uint64_t x = *(uint64_t *) arg;
  for (int i = 0; i < 20000; i++)
    {
      struct slot *s = &mine[next (&x) % 500];
      if (s->p != NULL)
	{
	  check (s->p, s->n);
	  free (s->p);
	  s->p = NULL;
	}
      else
	{
	  s->n = some_size (&x);
	  fill (s->p = xmalloc (s->n), s->n);
	}
    }
  return NULL;
}

static void
in_child (uint64_t x, struct slot *slots)
{
  pthread_t t;
  alarm (60);
  /* The blocks of the parent are here too.  Another thread can have been about
     to change one of those that are shared.  */
  for (int i = 0; i < SLOTS; i++)
    {
      if (slots[i].p != NULL)
	{
	  check (slots[i].p, slots[i].n);
	  free (slots[i].p);
	}
      if (pthread_mutex_trylock (&shared[i].lock) == 0 && shared[i].p != NULL)
	{
	  check (shared[i].p, shared[i].n);
	  free (shared[i].p);
	}
    }
  child_work (&x);
  malloc_trim (0);
  CHECK (pthread_create (&t, NULL, child_work, &x) == 0);
  CHECK (pthread_join (t, NULL) == 0);
  _exit (0);
}

static void *
work (void *arg)
{
  uint64_t x = seed * 1000003 + (uintptr_t) arg * 7919 + 1;
  struct slot *mine = calloc (SLOTS, sizeof *mine);
  CHECK (mine != NULL);
  struct last *last = xmalloc (sizeof *last);
  last->left = 3;
  CHECK (pthread_setspecific (key, last) == 0);
  double end = now () + seconds;
  /* A thread uses few or many blocks.  */
  size_t slots = next (&x) % 2 ? most_slots : 100;
  while (now () < end)
    for (int k = 0; k < 2000; k++)
      {
	uint64_t r = next (&x) >> 4;
	struct slot *s = &mine[r % slots];
	if (s->p != NULL)
	  check (s->p, s->n);
	switch ((r >> 20) % 8)
	  {
	  case 0:
	    /* Swap with a block that any thread has allocated.  */
	    {
	      size_t i = (r >> 30) % SLOTS;
	      pthread_mutex_lock (&shared[i].lock);
	      struct slot t = { shared[i].p, shared[i].n };
	      shared[i].p = s->p;
	      shared[i].n = s->n;
	      pthread_mutex_unlock (&shared[i].lock);
	      *s = t;
	    }
	    break;
	  case 1:
	    if (s->p != NULL)
	      {
		size_t n = some_size (&x), old = s->n;
		unsigned char c = mark (s->p, old);
		unsigned char *p = realloc (s->p, n);
		CHECK (p != NULL);
		for (size_t i = sizeof n; i < n && i < old && old >= sizeof n;
		     i++)
		  CHECK (p[i] == c);
		s->p = p;
		s->n = n;
		fill (p, n);
	      }
	    break;
	  case 2:
	    if (s->p == NULL)
	      {
		s->n = some_size (&x);
		size_t a = 16UL << (r >> 40) % 10;
		s->p = memalign (a, s->n);
		CHECK (s->p != NULL && (uintptr_t) s->p % a == 0);
		fill (s->p, s->n);
	      }
	    break;
	  default:
	    if (s->p != NULL)
	      {
		free (s->p);
		s->p = NULL;
	      }
	    else
	      {
		s->n = some_size (&x);
		fill (s->p = xmalloc (s->n), s->n);
	      }
	  }
	if (r % 100003 == 0)
	  malloc_trim (0);
	else if (r % 100003 == 1)
	  {
	    /* For its locks.  */
	    struct mallinfo2 m = mallinfo2 ();
	    CHECK (m.arena > 0);
	  }
	else if (r % 100003 == 2)
	  {
	    pid_t pid = fork ();
	    CHECK (pid >= 0);
	    if (pid == 0)
	      in_child (x, mine);
	    int status;
	    CHECK (waitpid (pid, &status, 0) == pid);
	    if (status != 0)
	      FAIL ("child: status %#x", status);
	  }
      }
  for (int i = 0; i < SLOTS; i++)
    if (mine[i].p != NULL)
      {
	check (mine[i].p, mine[i].n);
	free (mine[i].p);
      }
  free (mine);
  return NULL;
}

static void
test_threads (int threads, int rounds)
{
  malloc_trim (0);
  size_t before = mallinfo2 ().uordblks;
  for (int i = 0; i < SLOTS; i++)
    pthread_mutex_init (&shared[i].lock, NULL);
  uintptr_t id = 0;
  pthread_t t[threads];
  for (int i = 0; i < threads; i++)
    CHECK (pthread_create (&t[i], NULL, work, (void *) id++) == 0);
  /* As one ends, the next one starts.  */
  for (int r = 0; r < rounds; r++)
    for (int i = 0; i < threads; i++)
      {
	CHECK (pthread_join (t[i], NULL) == 0);
	CHECK (pthread_create (&t[i], NULL, work, (void *) id++) == 0);
      }
  for (int i = 0; i < threads; i++)
    CHECK (pthread_join (t[i], NULL) == 0);
  for (int i = 0; i < SLOTS; i++)
    if (shared[i].p != NULL)
      {
	check (shared[i].p, shared[i].n);
	free (shared[i].p);
	shared[i].p = NULL;
      }
  /* The threads have given everything back.  What describes an arena counts as
     used, and each thread can have needed a new one.  */
  malloc_trim (0);
  size_t after = mallinfo2 ().uordblks;
  if (after > before + 100000 + threads * 8192 || before > after + 100000)
    FAIL ("in use: %zu before the threads and %zu after", before, after);
}

/* The memory of a thread serves the next one, also what mallinfo2 does not
   count.  */
static void
test_short_threads (void)
{
  size_t before = 0;
  for (int i = 0; i < 1000; i++)
    {
      pthread_t t;
      CHECK (pthread_create (&t, NULL, one_of_each, NULL) == 0);
      CHECK (pthread_join (t, NULL) == 0);
      if (i == 99)
	before = address_space (NULL);
    }
  size_t after = address_space (NULL);
  if (after > before + (8 << 20))
    FAIL ("the address space grew from %zu to %zu", before, after);
}

/* Threads that use much memory and end give it back.  But if others do the same
   shortly after, these find it there.  */
enum { PEAKS = 4, PEAK_BYTES = 30000000 };
static pthread_barrier_t peaks;

static void *
peak (void *arg)
{
  int size = *(int *) arg, n = PEAK_BYTES / size;
  void **p = xmalloc (n * sizeof *p);
  for (int i = 0; i < n; i++)
    fill (p[i] = xmalloc (size), size);
  pthread_barrier_wait (&peaks);
  for (int i = 0; i < n; i++)
    free (p[i]);
  free (p);
  return arg;
}

static void
ended (int size)
{
  const size_t bytes = (size_t) PEAKS * PEAK_BYTES;
  size_t before, after;
  CHECK (pthread_barrier_init (&peaks, NULL, PEAKS) == 0);
  malloc_trim (0);
  address_space (&before);
  for (int round = 0; round < 3; round++)
    {
      pthread_t t[PEAKS];
      struct rusage start, end;
      getrusage (RUSAGE_SELF, &start);
      for (int i = 0; i < PEAKS; i++)
	CHECK (pthread_create (&t[i], NULL, peak, &size) == 0);
      for (int i = 0; i < PEAKS; i++)
	CHECK (pthread_join (t[i], NULL) == 0);
      getrusage (RUSAGE_SELF, &end);
      address_space (&after);
      if (round == 0 && after > before + bytes / 2)
	FAIL ("%zu bytes are resident before the threads and %zu after", before,
	      after);
      size_t faults = end.ru_minflt - start.ru_minflt;
      /* With a trim threshold, each free of a larger block can give back what
	 is at the end of the heap.  */
      if (round == 2 && faults > bytes / getpagesize () / 2
	  && (size <= SMALL || getenv ("MALLOC_TRIM_THRESHOLD_") == NULL))
	FAIL ("threads one after another have %zu page faults", faults);
    }
}

/* Have TEST done with ARG in a process of its own.  */
static void
alone (void (*test) (int), int arg)
{
  int status;
  pid_t pid = fork ();
  CHECK (pid >= 0);
  if (pid == 0)
    {
      alarm (60);
      test (arg);
      _exit (0);
    }
  CHECK (waitpid (pid, &status, 0) == pid && status == 0);
}

/* No other thread has just ended there.  */
static void
test_ended (void)
{
  const char *t = getenv ("GLIBC_TUNABLES");
  if ((t != NULL && strstr (t, "trim_overhead=0") != NULL)
      || arena_max () != 0)
    return;
  alone (ended, 1000);
  alone (ended, 20000);
}

/* A thread writes to memory that it has freed, and ends.  What it wrote is not
   taken for the end of the pages in use: those of LAST would be released.  */
static void *
write_after_free (void *arg)
{
  enum { N = 40, SIZE = 100000 };
  char *p[N];
  for (int i = 0; i < N; i++)
    p[i] = memset (xmalloc (SIZE), 1, SIZE);
  char *last = memset (xmalloc (SIZE), 1, SIZE);
  for (int i = 0; i < N; i++)
    free (p[i]);
  /* struct line_node.  */
  *(uintptr_t *) (p[0] + 64) = (uintptr_t) last + SIZE;
  return arg;
}

static void
damaged_node (void)
{
  pthread_t t;
  CHECK (pthread_create (&t, NULL, write_after_free, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
}

/* If a thread needs more than one heap, its slabs are in the next one, and not
   in the main arena.  */
enum { SECOND = 18000, SECOND_SIZE = 5000 };

static void *
second_heap (void *arg)
{
  extern char end[];			/* The main arena is after it.  */
  void **p = xmalloc (SECOND * sizeof *p);
  int in_main = 0;
  for (int i = 0; i < SECOND; i++)
    *(char *) (p[i] = xmalloc (SECOND_SIZE)) = 1;
  char *stop = sbrk (0);
  for (int i = 0; i < SECOND; i++)
    {
      in_main += (char *) p[i] >= end && (char *) p[i] < stop;
      free (p[i]);
    }
  free (p);
  if (in_main > 0)
    FAIL ("%d blocks of a thread are in the main arena", in_main);
  return arg;
}

static void
test_second_heap (void)
{
  pthread_t t;
  CHECK (pthread_create (&t, NULL, second_heap, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
}

/* One thread allocates and another one frees.  The memory must not grow with
   the number of blocks.  */
enum { QUEUE = 4096 };
static void *volatile queue[QUEUE];

static void *
consumer (void *arg)
{
  (void) arg;
  for (size_t i = 0; i < 3000000; i++)
    {
      void *p;
      while ((p = __atomic_exchange_n (&queue[i % QUEUE], NULL,
				       __ATOMIC_ACQ_REL)) == NULL)
	sched_yield ();
      check (p, i % 200 + 1);
      free (p);
    }
  return NULL;
}

static void
test_queue (void)
{
  pthread_t t;
  size_t before = mallinfo2 ().arena;
  CHECK (pthread_create (&t, NULL, consumer, NULL) == 0);
  for (size_t i = 0; i < 3000000; i++)
    {
      void *p = xmalloc (i % 200 + 1);
      fill (p, i % 200 + 1);
      while (__atomic_load_n (&queue[i % QUEUE], __ATOMIC_ACQUIRE) != NULL)
	sched_yield ();
      __atomic_store_n (&queue[i % QUEUE], p, __ATOMIC_RELEASE);
    }
  CHECK (pthread_join (t, NULL) == 0);
  size_t after = mallinfo2 ().arena;
  if (after > before + (30 << 20))
    FAIL ("the heap grew from %zu to %zu", before, after);
}

/* Exchange packs of each size with a bin in both directions, and end with an
   empty one besides the one in use.  The blocks that are left go to ARG.  */
enum { MANY = 600, LEFT = 150, SIZES = 80 };

static void *
many_of_each (void *arg)
{
  void **left = arg, *p[MANY];
  for (size_t n = 1; n <= SMALL; left += LEFT)
    {
      for (int round = 0; round < 3; round++)
	{
	  for (int i = 0; i < MANY; i++)
	    p[i] = xmalloc (n);
	  for (int i = 0; i < MANY; i++)
	    free (p[i]);
	}
      for (int i = 0; i < LEFT; i++)
	left[i] = xmalloc (n);
      n = malloc_usable_size (left[0]) + 1;
    }
  return NULL;
}

/* The same work again needs no more memory for packs and slabs.  mallinfo2
   does not count that.  */
static void
test_meta (void)
{
  static void *left[SIZES * LEFT];
  int before = 0;
  for (int i = 0; i < 60; i++)
    {
      pthread_t t;
      CHECK (pthread_create (&t, NULL, many_of_each, left) == 0);
      CHECK (pthread_join (t, NULL) == 0);
      for (int j = 0; j < SIZES * LEFT; j++)
	free (left[j]);
      malloc_trim (0);
      if (i == 9)
	before = metas;
    }
  if (metas > before + 1)
    FAIL ("memory for packs and slabs: %d pieces at first and %d later",
	  before, metas);
}

/* A slab between two used ones that becomes free is used again, also for
   another size, and if larger free chunks have no place for one.  */
static void
test_holes (void)
{
  enum { SLABS = 400, BIG = 64, N = SLABS * 63 };
  static void *p[N], *q[SLABS / 2 * 127], *big[BIG], *between[BIG];
  malloc_trim (0);
  for (int i = 0; i < BIG; i++)
    {
      big[i] = xmalloc (70000);
      between[i] = xmalloc (SMALL + 1000);
    }
  for (int i = 0; i < N; i++)
    p[i] = xmalloc (1024);
  for (int i = 0; i < BIG; i++)
    free (big[i]);
  for (int i = 0; i < N; i++)
    if ((uintptr_t) p[i] >> 16 & 1)
      {
	free (p[i]);
	p[i] = NULL;
      }
  malloc_trim (0);
  size_t before = mallinfo2 ().arena;
  for (int i = 0; i < SLABS / 2 * 127 * 3 / 4; i++)
    q[i] = xmalloc (512);
  size_t after = mallinfo2 ().arena;
  if (after > before + (SLABS / 8 << 16))
    FAIL ("with %d holes the heap grew from %zu to %zu", SLABS / 2, before,
	  after);
  for (int i = 0; i < SLABS / 2 * 127 * 3 / 4; i++)
    free (q[i]);
  for (int i = 0; i < N; i++)
    free (p[i]);
  for (int i = 0; i < BIG; i++)
    free (between[i]);
}

/* Blocks that another thread frees come back to the thread that has
   allocated them.  */
enum { BACK = 1000 };

static void *
free_all (void *arg)
{
  void **p = arg;
  for (int i = 0; i < BACK; i++)
    free (p[i]);
  return NULL;
}

static void
test_back (void)
{
  static void *p[BACK], *q[BACK];
  uintptr_t was[BACK];
  pthread_t t;
  int same = 0;
  malloc_trim (0);
  for (int i = 0; i < BACK; i++)
    was[i] = (uintptr_t) (p[i] = xmalloc (100));
  CHECK (pthread_create (&t, NULL, free_all, p) == 0);
  CHECK (pthread_join (t, NULL) == 0);
  for (int i = 0; i < BACK; i++)
    {
      q[i] = xmalloc (100);
      for (int j = 0; j < BACK; j++)
	same += (uintptr_t) q[i] == was[j];
    }
  if (same < BACK / 2)
    FAIL ("only %d of %d blocks came back", same, BACK);
  free_all (q);
}

/* What is free counts as free without malloc_trim too, apart from two packs of
   a thread, and a thread that needs one block does not take many.  */
static void *
count_one (void *arg)
{
  /* Have an arena first.  */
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
test_counts (void)
{
  enum { N = 20000 };
  static void *p[N];
  pthread_t t;
  malloc_trim (0);
  size_t before = mallinfo2 ().uordblks;
  for (int i = 0; i < N; i++)
    p[i] = xmalloc (100);
  for (int i = 0; i < N; i++)
    free (p[i]);
  size_t after = mallinfo2 ().uordblks;
  if (after > before + 65536)
    FAIL ("in use: %zu before and %zu after", before, after);
  CHECK (pthread_create (&t, NULL, count_one, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
}

/* One thread frees blocks of two parts in turn, so that the packs have both.
   Everything counts as free after that, and is.  */
static void *
allocate_all (void *arg)
{
  void **p = arg;
  for (int i = 0; i < BACK; i++)
    p[i] = xmalloc (100);
  return arg;
}

static void
test_two_parts (void)
{
  static void *p[BACK], *q[BACK];
  pthread_t t;
  size_t arena = 0, first = 0;
  for (int round = 0; round < 30; round++)
    {
      malloc_trim (0);
      size_t before = mallinfo2 ().uordblks;
      CHECK (pthread_create (&t, NULL, allocate_all, p) == 0);
      allocate_all (q);
      CHECK (pthread_join (t, NULL) == 0);
      for (int i = 0; i < BACK; i++)
	{
	  free (p[i]);
	  free (q[i]);
	}
      malloc_trim (0);
      size_t after = mallinfo2 ().uordblks;
      if (after > before + 4096 || before > after + 4096)
	FAIL ("in use: %zu before and %zu after", before, after);
      arena = mallinfo2 ().arena;
      if (round == 2)
	first = arena;
    }
  if (arena > first + 1000000)
    FAIL ("the arenas grow from %zu to %zu", first, arena);
}

/* malloc_trim frees the slab that a bin has kept.  No other slab has blocks of
   this size.  */
static void
trim_idle (int rounds)
{
  size_t before = mallinfo2 ().arena;
  for (int i = 0; i < rounds; i++)
    {
      free (xmalloc (SMALL));
      malloc_trim (0);
    }
  size_t after = mallinfo2 ().arena;
  if (after > before + 4000000)
    FAIL ("the main arena grows from %zu to %zu", before, after);
}

/* calloc must clear what the heap of a thread has kept, since madvise has
   failed.  */
static void *
calloc_kept (void *arg)
{
  enum { N = 200, BYTES = 100000 };
  static char *p[N];
  free (xmalloc (BYTES));
  for (int round = 0; round < 3; round++)
    {
      void *first = xmalloc (BYTES);
      for (int i = 0; i < N; i++)
	memset (p[i] = xmalloc (BYTES), 0xff, BYTES);
      no_madvise = true;
      for (int i = N; i-- > 0;)
	free (p[i]);
      malloc_trim (0);
      for (int i = 0; i < N; i++)
	{
	  CHECK ((p[i] = calloc (BYTES, 1)) != NULL);
	  for (int j = 0; j < BYTES; j++)
	    if (p[i][j] != 0)
	      FAIL ("byte %d of block %d is not zero", j, i);
	}
      no_madvise = false;
      for (int i = 0; i < N; i++)
	free (p[i]);
      free (first);
    }
  return arg;
}

static void
test_calloc_kept (void)
{
  pthread_t t;
  CHECK (pthread_create (&t, NULL, calloc_kept, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
}

/* realloc copies all usable bytes of a block with a mapping of its own.  */
static void
test_mremap (void)
{
  /* More than all that is free in the heap.  */
  struct mallinfo2 before = mallinfo2 ();
  size_t size = before.fordblks + (40 << 20);
  char *p = address_of (xmalloc (size));
  CHECK (mallinfo2 ().hblks == before.hblks + 1);
  size_t n = malloc_usable_size (p);
  memset (p, 1, n);
  no_mremap = true;
  p = address_of (realloc (p, size + (4 << 20)));
  no_mremap = false;
  CHECK (p != NULL);
  for (size_t i = 0; i < n; i++)
    if (p[i] != 1)
      FAIL ("realloc has lost byte %zu of %zu", i, n);
  free (p);
}

/* realloc gives memory back, and does not copy at each step.  */
static void
test_realloc_steps (void)
{
  char *p = xmalloc (SMALL);
  CHECK ((p = realloc (p, 100)) != NULL);
  CHECK (malloc_usable_size (p) <= SMALL / 2);
  free (p);
  int moves = 0;
  p = xmalloc (1);
  for (size_t n = 2; n <= SMALL; n++)
    {
      uintptr_t old = (uintptr_t) p;
      CHECK ((p = realloc (p, n)) != NULL);
      moves += (uintptr_t) p != old;
    }
  free (p);
  if (moves > 45)
    FAIL ("realloc has moved the block %d times", moves);
}

/* free fills blocks from before mallopt too.  */
static void
test_perturb_free (void)
{
  char *p = xmalloc (2000), *a = address_of (p);
  memset (p, 1, 2000);
  CHECK (mallopt (M_PERTURB, 0xa5) == 1);
  free (p);
  for (int i = 64; i < 2000; i++)
    CHECK ((unsigned char) a[i] == 0xa5);
  CHECK (mallopt (M_PERTURB, 0) == 1);
}

/* A new thread takes blocks from where one that has ended did.  In the child
   of fork, it does not share the part of the thread that called fork, if there
   are more.  */
static void *
tiny_block (void *arg)
{
  (void) arg;
  return xmalloc (16);
}

/* Another thread has a slab of its own if PARTS is more than 1.  Both threads
   have only one CPU, which does not count if the program has started with
   more.  */
static void
test_parts (int parts)
{
  cpu_set_t set, one;
  pthread_t t;
  void *p, *q = tiny_block (NULL);
  CHECK (sched_getaffinity (0, sizeof set, &set) == 0);
  CPU_ZERO (&one);
  for (int i = 0; CPU_COUNT (&one) == 0; i++)
    if (CPU_ISSET (i, &set))
      CPU_SET (i, &one);
  CHECK (sched_setaffinity (0, sizeof one, &one) == 0);
  CHECK (pthread_create (&t, NULL, tiny_block, NULL) == 0);
  CHECK (pthread_join (t, &p) == 0);
  if ((parts > 1) == ((uintptr_t) p >> 16 == (uintptr_t) q >> 16))
    FAIL ("%d parts, but the slabs are %p and %p", parts, p, q);
}

/* The same if the program starts with one CPU, or with arena_max.  */
static void
test_parts_again (int with_arena_max)
{
  cpu_set_t one;
  if (with_arena_max)
    CHECK (setenv ("MALLOC_ARENA_MAX", "1", 1) == 0);
  else
    {
      CPU_ZERO (&one);
      CPU_SET (sched_getcpu (), &one);
      CHECK (sched_setaffinity (0, sizeof one, &one) == 0);
    }
  execl ("/proc/self/exe", "tst-small", "one part", NULL);
  FAIL ("cannot run the test again");
}

static void
test_fork_parts (void)
{
  void *block[2];
  for (int i = 0; i < 2; i++)
    {
      pthread_t t;
      CHECK (pthread_create (&t, NULL, tiny_block, NULL) == 0);
      CHECK (pthread_join (t, &block[i]) == 0);
    }
  if ((uintptr_t) block[0] >> 16 != (uintptr_t) block[1] >> 16)
    FAIL ("a thread does not take the place of one that has ended");
  free (block[0]);
  free (block[1]);

  free (xmalloc (16));
  malloc_trim (0);
  pid_t pid = fork ();
  CHECK (pid >= 0);
  if (pid == 0)
    {
      pthread_t t;
      void *p, *q = tiny_block (NULL);
      alarm (60);
      CHECK (pthread_create (&t, NULL, tiny_block, NULL) == 0);
      CHECK (pthread_join (t, &p) == 0);
      if (parts () > 1 && (uintptr_t) p >> 16 == (uintptr_t) q >> 16)
	FAIL ("two threads share a slab after fork");
      _exit (0);
    }
  int status;
  CHECK (waitpid (pid, &status, 0) == pid);
  if (status != 0)
    FAIL ("child: status %#x", status);
}

/* The pages that malloc_trim gives back have no byte of a used block, for each
   size.  */
static void
test_trim_contents (void)
{
  enum { BYTES = 4 << 20 };
  static void *p[BYTES / 16];
  for (size_t n = 1, size; n <= SMALL; n = size + 1)
    {
      size = malloc_usable_size (p[0] = xmalloc (n));
      size_t count = BYTES / size, step = 1 + 20000 / size;
      for (size_t i = 1; i < count; i++)
	p[i] = xmalloc (size);
      for (size_t i = 0; i < count; i++)
	fill (p[i], size);
      for (size_t i = 0; i < count; i++)
	if (i % (step + 1) != 0)
	  free (p[i]);
      malloc_trim (0);
      for (size_t i = 0; i < count; i += step + 1)
	{
	  check (p[i], size);
	  free (p[i]);
	}
    }
}

int
main (int argc, char **argv)
{
  check_hymalloc ();
  if (no_slabs ())
    UNSUPPORTED ("small blocks do not come from slabs");
  /* Also if a thread waits forever.  */
  alarm (argc == 3 ? 0 : 900);
  CHECK (pthread_key_create (&key, at_exit) == 0);
  if (argc == 3)
    {
      seed = strtoul (argv[1], NULL, 0);
      test_threads (THREADS, atof (argv[2]) / seconds);
      return 0;
    }
  if (argc == 2)
    {
      test_parts (1);
      return 0;
    }
  alone (test_parts, parts ());
  alone (test_parts_again, 0);
  if (getenv ("GLIBC_TUNABLES") == NULL
      || strstr (getenv ("GLIBC_TUNABLES"), "arena_max") == NULL)
    alone (test_parts_again, 1);
  test_ended ();
  if (arena_max () != 1
      && (getenv ("GLIBC_TUNABLES") == NULL
	  || strstr (getenv ("GLIBC_TUNABLES"), "trim_overhead=0") == NULL))
    must_abort (damaged_node, "a write to a free chunk",
		"corrupted tree of free chunks");
  alone (trim_idle, 100);
  /* First, since other free memory would hide that holes are not found.  */
  test_holes ();
  test_sizes ();
  test_aligned ();
  test_calloc (NULL);
  test_realloc ();
  test_realloc_steps ();
  must_abort (twice_at_once, "free of a free block", "double free");
  must_abort (twice_cancelled, "free of a free block in a cancelled thread",
	      "double free");
  must_abort (twice_later, "free of a block that was freed before another",
	      "double free");
  must_abort (inside, "free inside a block", "invalid pointer");
  must_abort (never_used, "free of a block never returned", "double free");
  must_abort (before_first, "free before the blocks", "invalid pointer");
  /* In the main arena, another check comes first.  */
  if (arena_max () != 1)
    must_abort (in_a_thread, "a wrong size of the top chunk",
		"assertion failed");
  test_full ();
  test_statistics ();
  test_signal ();
  test_trim_pages ();
  test_trim_contents ();
  test_reuse ();
  test_border ();
  test_limit ();
  test_no_meta ();
  test_perturb ();
  test_perturb_free ();
  pthread_t t;
  CHECK (pthread_create (&t, NULL, test_calloc, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
  test_counts ();
  test_back ();
  test_fork_parts ();
  if (arena_max () != 1)
    test_second_heap ();
  test_two_parts ();
  test_calloc_kept ();
  test_mremap ();
  test_meta ();
  test_short_threads ();
  test_queue ();
  test_threads (THREADS, ROUNDS);
  /* More threads than CPUs, which can be many.  */
  most_slots = 100;
  test_threads (get_nprocs () + 2, 3);
  return 0;
}

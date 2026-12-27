/* Checks for blocks of up to 64 KiB that tst-small-more does not have.  Each
   one runs in a process of its own.  */

#undef _FORTIFY_SOURCE
#include "test.h"
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>

/* No time passes unless the test says so, so that nothing goes because it is
   not used.  */
static volatile long ms;

int
clock_gettime (clockid_t id, struct timespec *t)
{
  *t = (struct timespec) { 1000000 + ms / 1000, ms % 1000 * 1000000 };
  return 0;
}

enum { N = 20000, SIZE = 1000 };
static char *p[N];

static void
allocate_all (void)
{
  for (int i = 0; i < N; i++)
    p[i] = xmalloc (SIZE);
}

/* In random order.  */
static void
free_all (void)
{
  static uint64_t x = 1;
  for (int i = N - 1; i > 0; i--)
    {
      x = x * 6364136223846793005 + 1;
      int j = (x >> 32) % (i + 1);
      char *q = p[i];
      p[i] = p[j];
      p[j] = q;
    }
  for (int i = 0; i < N; i++)
    free (p[i]);
}

/* How many blocks come after the one allocated before: nearly all if they are
   from slabs, and few if they are from packs that were kept.  */
static int
in_order (void)
{
  int n = 0;
  for (int i = 1; i < N; i++)
    n += p[i] - p[i - 1] == 1024;
  return n;
}

/* A program that needs the same blocks again and again finds them in packs.  */
static void
test_learn (void)
{
  for (int i = 0; i < 10; i++)
    {
      allocate_all ();
      free_all ();
    }
  allocate_all ();
  if (in_order () > N / 2)
    FAIL ("%d of %d blocks were put back into their slabs", in_order (), N);
}

/* A new slab has as many bytes of other sizes put back, and not more.  */
static void
test_debt (void)
{
  enum { OTHER = 500 };
  char *q[OTHER];
  for (int i = 0; i < 10; i++)
    {
      allocate_all ();
      free_all ();
    }
  for (int round = 0; round < 10000; round++)
    {
      for (int i = 0; i < OTHER; i++)
	q[i] = xmalloc (100);
      for (int i = 0; i < OTHER; i++)
	free (q[i]);
    }
  allocate_all ();
  if (in_order () > N / 2)
    FAIL ("%d of %d blocks were put back for one slab", in_order (), N);
}

/* With a limit of the address space, what is kept of one size does not make
   malloc fail for another one.  */
static void
test_other_size (void)
{
  enum { BYTES = 100 << 20 };
  static const size_t sizes[] = { 1000, 56000, 8000, 9000, 40960, 5000000 };
  static char *q[BYTES / 1000];
  unsigned long pages;
  FILE *f = fopen ("/proc/self/statm", "r");
  CHECK (f != NULL && fscanf (f, "%lu", &pages) == 1);
  fclose (f);
  struct rlimit limit;
  limit.rlim_cur = limit.rlim_max = pages * getpagesize () + BYTES / 2 * 3L;
  CHECK (setrlimit (RLIMIT_AS, &limit) == 0);
  for (int s = 0; s < 6; s++)
    for (int round = 0; round < 3; round++)
      {
	size_t n = BYTES / sizes[s];
	for (size_t i = 0; i < n; i++)
	  if ((q[i] = malloc (sizes[s])) == NULL)
	    FAIL ("malloc (%zu) fails with %zu of %d bytes in use", sizes[s],
		  i * sizes[s], BYTES);
	for (size_t i = 0; i < n; i++)
	  free (q[i]);
      }
}

/* A program that needs much memory every 200 ms.  That its packs go in between
   is a mistake that is not made again and again.  */
static void
test_again (void)
{
  char *q[200];
  int packs = 0;
  for (int round = 0; round < 40; round++)
    {
      allocate_all ();
      packs += round >= 20 && in_order () < N / 2;
      free_all ();
      for (int i = 0; i < 200; i++, ms++)
	for (int k = 0; k < 20; k++)
	  {
	    for (int j = 0; j < 200; j++)
	      q[j] = xmalloc (100);
	    for (int j = 0; j < 200; j++)
	      free (q[j]);
	  }
    }
  if (packs < 10)
    FAIL ("only %d of 20 times the blocks were still in packs", packs);
}

/* The last thread gives back its slabs of all sizes, the last one too.  */
static void *
use_large (void *arg)
{
  for (size_t size = 18432; size <= 65536; size += size < 32768 ? 2048 : 4096)
    {
      char *q[60];
      int n = (1 << 20) / size;
      for (int i = 0; i < n; i++)
	memset (q[i] = xmalloc (size), 1, size);
      for (int i = 0; i < n; i++)
	free (q[i]);
    }
  return arg;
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

static void
test_end_slabs (void)
{
  pthread_t t;
  if (parts () == 1)
    UNSUPPORTED ("the main thread has the same part");
  CHECK (prctl (PR_SET_THP_DISABLE, 1, 0, 0, 0) == 0);
  free (xmalloc (100));
  size_t before = resident ();
  CHECK (pthread_create (&t, NULL, use_large, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
  size_t after = resident ();
  if (after > before + (3 << 20))
    FAIL ("%zu bytes are resident before the thread and %zu after", before, after);
}

/* What threads that have ended had left is not what a bin should have kept.  */
static void *
use_some (void *arg)
{
  char *q[350];
  for (int i = 0; i < 350; i++)
    q[i] = xmalloc (SIZE);
  for (int i = 0; i < 350; i++)
    free (q[i]);
  return arg;
}

static void *
use_much (void *arg)
{
  allocate_all ();
  for (int i = 0; i < N; i++)
    free (p[i]);
  allocate_all ();
  if (in_order () < N / 2)
    FAIL ("only %d of %d blocks were put back into their slabs", in_order (),
	  N);
  return arg;
}

static void
test_ended (void)
{
  for (int i = 0; i < 400; i++)
    {
      pthread_t t;
      CHECK (pthread_create (&t, NULL, use_some, NULL) == 0);
      CHECK (pthread_join (t, NULL) == 0);
      /* Time for what it has left to go back.  */
      for (int k = 0; k < 30; k++, ms += 10)
	for (int j = 0; j < 200; j++)
	  free (xmalloc (100000));
    }
  pthread_t t;
  CHECK (pthread_create (&t, NULL, use_much, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
}

/* Many threads that wait do not keep the large blocks that they have used.  */
static pthread_barrier_t barrier;

static void *
use_and_wait (void *arg)
{
  free (xmalloc (100));
  pthread_barrier_wait (&barrier);
  for (int round = 0; round < 3; round++)
    use_large (NULL);
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  return arg;
}

static void
test_waiting (void)
{
  if (parts () > 32)
    UNSUPPORTED ("needs too many threads");
  int n = 8 * parts ();
  pthread_t t[n];
  pthread_attr_t small;
  CHECK (prctl (PR_SET_THP_DISABLE, 1, 0, 0, 0) == 0);
  CHECK (pthread_attr_init (&small) == 0);
  CHECK (pthread_attr_setstacksize (&small, 256 << 10) == 0);
  CHECK (pthread_barrier_init (&barrier, NULL, n + 1) == 0);
  for (int i = 0; i < n; i++)
    CHECK (pthread_create (&t[i], &small, use_and_wait, NULL) == 0);
  size_t before = resident ();
  pthread_barrier_wait (&barrier);
  pthread_barrier_wait (&barrier);
  size_t after = resident ();
  /* Each one had 1 MiB of 16 sizes, one after the other.  */
  if (after > before + n * (9L << 19))
    FAIL ("%zu bytes are resident before and %zu after %d threads", before,
	  after, n);
  pthread_barrier_wait (&barrier);
  for (int i = 0; i < n; i++)
    CHECK (pthread_join (t[i], NULL) == 0);
}

/* A program that starts a thread for each request does not need more memory for
   each of them.  */
static void *
request (void *arg)
{
  void *q[10];
  for (int i = 0; i < 10; i++)
    q[i] = xmalloc (14000 + 5000 * i);
  for (int i = 0; i < 10; i++)
    free (q[i]);
  return arg;
}

static void
requests (int count)
{
  for (int i = 0; i < count; i++)
    {
      pthread_t t;
      CHECK (pthread_create (&t, NULL, request, NULL) == 0);
      CHECK (pthread_join (t, NULL) == 0);
    }
}

static void
test_requests (void)
{
  /* The system can make huge pages of the heap at any time.  */
  CHECK (prctl (PR_SET_THP_DISABLE, 1, 0, 0, 0) == 0);
  /* The main thread uses the same sizes, in its own part.  */
  for (int i = 0; i < 10; i++)
    CHECK (malloc (14000 + 5000 * i) != NULL);
  requests (500);
  size_t before = resident ();
  requests (4000);
  size_t after = resident ();
  if (after > before + (1 << 20))
    FAIL ("%zu bytes are resident after 500 threads and %zu after 4500", before,
	  after);
}

/* A program that needs a few MiB of one size after the other does not keep as
   much of each.  */
static void
test_sizes (void)
{
  static const size_t sizes[] = { 24, 112, 448, 1200, 4000, 15000, 48, 900,
				  8000, 60000, 80, 640 };
  enum { SIZES = 12, BYTES = 16 << 20 };
  static char *q[BYTES / 24];
  uint64_t x = 1;
  CHECK (prctl (PR_SET_THP_DISABLE, 1, 0, 0, 0) == 0);
  memset (q, 1, sizeof q);
  size_t before = resident (), most = 0;
  for (int i = 0; i < 9 * SIZES; i++)
    {
      size_t size = sizes[i / 3 % SIZES], n = BYTES / size;
      for (size_t j = 0; j < n; j++)
	memset (q[j] = xmalloc (size), 1, size);
      size_t now = resident () - before;
      most = now > most ? now : most;
      for (size_t j = n - 1; j > 0; j--)
	{
	  x = x * 6364136223846793005 + 1;
	  size_t k = (x >> 32) % (j + 1);
	  char *other = q[j];
	  q[j] = q[k];
	  q[k] = other;
	}
      for (size_t j = 0; j < n; j++)
	free (q[j]);
    }
  if (most > 10L * BYTES)
    FAIL ("%zu MiB are resident for %d in use", most >> 20, BYTES >> 20);
}

#define T(name) { #name, test_##name }
static const struct { const char *name; void (*test) (void); } tests[]
  = { T (learn), T (debt), T (other_size), T (again), T (end_slabs),
      T (ended), T (sizes), T (waiting),
      T (requests) };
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
  for (int i = 0; i < TESTS; i++)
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

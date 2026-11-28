/* The functions of the malloc API, through libhymalloc.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <malloc.h>
#include <stdint.h>

#define ALIGNED(p, a) (((uintptr_t) (p) & ((a) - 1)) == 0)

/* Sizes that are too large, out of the sight of the compiler.  */
static volatile size_t huge = SIZE_MAX / 2;
static volatile size_t almost_max = SIZE_MAX - 4096;

int
main (void)
{
  check_hymalloc ();

  /* malloc, realloc and free, at sizes from the tcache to mmap.  */
  for (size_t n = 1; n <= (size_t) 64 << 20; n *= 3)
    {
      unsigned char *p = xmalloc (n);
      CHECK (ALIGNED (p, 2 * sizeof (size_t)));
      CHECK (malloc_usable_size (p) >= n);
      memset (p, 0x5a, n);
      unsigned char *q = realloc (p, 2 * n);
      CHECK (q != NULL);
      for (size_t i = 0; i < n; i += 4093)
	CHECK (q[i] == 0x5a);
      CHECK (q[n - 1] == 0x5a);
      q = realloc (q, n / 2 + 1);
      CHECK (q != NULL && q[n / 2] == 0x5a);
      free (q);
    }
  free (NULL);

  /* calloc clears memory, also memory that was used before.  */
  for (int round = 0; round < 2; round++)
    for (size_t n = 1; n <= (size_t) 4 << 20; n *= 5)
      {
	unsigned char *p = calloc (n, 1);
	CHECK (p != NULL);
	for (size_t i = 0; i < n; i++)
	  if (p[i] != 0)
	    FAIL ("calloc (%zu, 1)[%zu] = %d", n, i, p[i]);
	memset (p, 0xff, n);
	free (p);
      }
  errno = 0;
  CHECK (calloc (huge, 4) == NULL && errno == ENOMEM);

  /* Aligned allocation.  */
  for (size_t a = 1; a <= (size_t) 1 << 20; a *= 2)
    {
      void *p = memalign (a, 100);
      CHECK (p != NULL && ALIGNED (p, a));
      free (p);
      p = aligned_alloc (a, 3 * a);
      CHECK (p != NULL && ALIGNED (p, a));
      free (p);
      if (a >= sizeof (void *))
	{
	  CHECK (posix_memalign (&p, a, 1000) == 0 && ALIGNED (p, a));
	  free (p);
	}
    }
  void *p;
  CHECK (posix_memalign (&p, 3, 16) == EINVAL);
  size_t ps = getpagesize ();
  p = valloc (10);
  CHECK (p != NULL && ALIGNED (p, ps));
  free (p);
  p = pvalloc (ps + 1);
  CHECK (p != NULL && ALIGNED (p, ps) && malloc_usable_size (p) >= 2 * ps);
  free (p);

  /* Sized free, which C libraries before glibc 2.43 lack, and
     reallocarray.  */
  void (*fs) (void *, size_t) = dlsym (RTLD_DEFAULT, "free_sized");
  void (*fas) (void *, size_t, size_t)
    = dlsym (RTLD_DEFAULT, "free_aligned_sized");
  CHECK (fs != NULL && fas != NULL);
  p = xmalloc (123);
  fs (p, 123);
  p = aligned_alloc (64, 640);
  CHECK (p != NULL);
  fas (p, 64, 640);
  errno = 0;
  CHECK (reallocarray (NULL, huge, 3) == NULL && errno == ENOMEM);
  p = reallocarray (NULL, 10, 10);
  CHECK (p != NULL && malloc_usable_size (p) >= 100);
  free (p);

  /* Too large requests fail with ENOMEM.  */
  errno = 0;
  CHECK (malloc (almost_max) == NULL && errno == ENOMEM);

  /* free keeps errno.  */
  p = xmalloc (1 << 20);
  errno = 1234;
  free (p);
  CHECK (errno == 1234);

  /* The statistics and settings.  */
  CHECK (mallopt (M_MMAP_THRESHOLD, 1 << 20) == 1);
  struct mallinfo2 mi = mallinfo2 ();
  CHECK (mi.arena > 0);
  malloc_trim (0);
  FILE *f = tmpfile ();
  CHECK (f != NULL && malloc_info (0, f) == 0 && ftell (f) > 0);
  fclose (f);

  /* The glibc names of the entry points.  */
  extern void *__libc_malloc (size_t);
  extern void __libc_free (void *);
  p = __libc_malloc (10);
  CHECK (p != NULL);
  __libc_free (p);

  return 0;
}

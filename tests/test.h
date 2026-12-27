/* Helpers for the tests of libhymalloc.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#ifndef HYMALLOC_TEST_H
#define HYMALLOC_TEST_H

#define _GNU_SOURCE 1
#include <dlfcn.h>
#include <errno.h>
#include <malloc.h>
#include <sched.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/sysinfo.h>
#include <unistd.h>

#define FAIL(...)							      \
  do {									      \
    fprintf (stderr, "%s:%d: ", __FILE__, __LINE__);			      \
    fprintf (stderr, __VA_ARGS__);					      \
    fputc ('\n', stderr);						      \
    exit (1);								      \
  } while (0)

#define CHECK(expr)							      \
  do {									      \
    if (!(expr))							      \
      FAIL ("check failed: %s", #expr);					      \
  } while (0)

#define UNSUPPORTED(...)						      \
  do {									      \
    printf ("unsupported: ");						      \
    printf (__VA_ARGS__);						      \
    putchar ('\n');							      \
    exit (77);								      \
  } while (0)

static inline void *
xmalloc (size_t n)
{
  void *p = malloc (n);
  if (p == NULL)
    FAIL ("malloc (%zu) failed", n);
  return p;
}

static inline int
count_arenas (void)
{
  FILE *f = tmpfile ();
  CHECK (f != NULL && malloc_info (0, f) == 0);
  rewind (f);
  char line[256];
  int n = 0;
  while (fgets (line, sizeof line, f) != NULL)
    if (strstr (line, "<heap nr=") != NULL)
      n++;
  fclose (f);
  return n;
}

/* The limit for arenas that the user has set, or 0.  */
static inline int
arena_max (void)
{
  const char *t = getenv ("GLIBC_TUNABLES");
  t = t != NULL ? strstr (t, "glibc.malloc.arena_max=") : NULL;
  if (t != NULL)
    return atoi (strchr (t, '=') + 1);
  t = getenv ("MALLOC_ARENA_MAX");
  return t != NULL ? atoi (t) : 0;
}

/* As many threads can have slabs of their own.  */
static inline int
parts (void)
{
  static int n;
  cpu_set_t set;
  if (n == 0)
    {
      n = get_nprocs ();
      if (sched_getaffinity (0, sizeof set, &set) == 0
	  && CPU_COUNT (&set) < n)
	n = CPU_COUNT (&set);
      if (arena_max () != 0 && arena_max () < n)
	n = arena_max ();
    }
  return n;
}

/* With these settings, all blocks come from malloc.c.  */
static inline int
no_slabs (void)
{
  const char *t = getenv ("GLIBC_TUNABLES");
  return (getenv ("MALLOC_PERTURB_") != NULL
	  || (t != NULL && (strstr (t, "glibc.malloc.tcache_count=0") != NULL
			    || strstr (t, "glibc.malloc.perturb=") != NULL)));
}

/* Return P as a pointer that the compiler does not track, to look at
   the pages of a block after it has been freed.  */
static inline char *
address_of (void *p)
{
  char *a = p;
  __asm__ ("" : "+r" (a));
  return a;
}

/* Fail unless malloc is the one of libhymalloc, so that a test never
   passes on the malloc of the C library by mistake.  With
   HYMALLOC_TEST_ANY_MALLOC set, any malloc will do, to check a test
   itself against another malloc.  */
static inline void
check_hymalloc (void)
{
  Dl_info info = { 0 };
  if (getenv ("HYMALLOC_TEST_ANY_MALLOC") != NULL)
    return;
  if (dladdr ((void *) malloc, &info) == 0 || info.dli_fname == NULL
      || strstr (info.dli_fname, "libhymalloc") == NULL)
    FAIL ("malloc does not come from libhymalloc but from %s",
	  info.dli_fname != NULL ? info.dli_fname : "?");
}

/* Run the test again with GLIBC_TUNABLES set to TUNABLES, unless this is
   that run already: the tunables are read before main.  */
static inline void
rerun_with_tunables (char **argv, const char *tunables)
{
  if (getenv ("HYMALLOC_TEST_RERUN") != NULL)
    return;
  setenv ("HYMALLOC_TEST_RERUN", "1", 1);
  setenv ("GLIBC_TUNABLES", tunables, 1);
  execv ("/proc/self/exe", argv);
  FAIL ("execv: %s", strerror (errno));
}

#endif

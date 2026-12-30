/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later
   Startup-only verification. No hot allocation wrappers. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <gnu/libc-version.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

typedef int (*main_fn) (int, char **, char **);
static main_fn actual_main;
static const char *profile;
static unsigned long (*take_events) (void);

static void
fail (const char *message)
{
  fprintf (stderr, "DIAG_ERROR %s\n", message);
  fflush (stderr);
  _exit (117);
}

static const char *
required (const char *key)
{
  const char *value = getenv (key);
  if (value == NULL || value[0] == 0)
    fail (key);
  return value;
}

static void *
provider (const char *name, const char *expected)
{
  Dl_info info;
  struct stat a, b;
  dlerror ();
  void *symbol = dlsym (RTLD_DEFAULT, name);
  if (symbol == NULL || dlerror () != NULL || dladdr (symbol, &info) == 0
      || info.dli_fname == NULL || stat (info.dli_fname, &a) != 0
      || stat (expected, &b) != 0 || a.st_dev != b.st_dev || a.st_ino != b.st_ino)
    {
      fprintf (stderr, "DIAG_ERROR provider mismatch: %s\n", name);
      fflush (stderr);
      _exit (117);
    }
  return symbol;
}

static void
finish (void)
{
  unsigned long events = take_events != NULL ? take_events () : 0;
  fprintf (stderr, "DIAG_FINISH profile=%s remaining_events=%lu\n", profile, events);
}

static int
wrapped_main (int argc, char **argv, char **envp)
{
  profile = required ("DIAG_PROFILE");
  const char *expected = required ("DIAG_PROVIDER");
  static const char *const names[] = {
    "malloc", "free", "calloc", "realloc", "posix_memalign",
    "aligned_alloc", "malloc_usable_size"
  };
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
    provider (names[i], expected);
  provider ("gnu_get_libc_version", required ("DIAG_LIBC"));
  if (strcmp (gnu_get_libc_version (), "2.44") != 0)
    fail ("wrong libc version");
  void *(*allocate) (size_t) = provider ("malloc", expected);
  void (*deallocate) (void *) = provider ("free", expected);
  volatile unsigned char *p = allocate (256);
  if (p == NULL)
    fail ("initial allocation");
  p[0] = 1;
  deallocate ((void *) p);
  int traced = strcmp (required ("DIAG_TRACED"), "1") == 0;
  dlerror ();
  void *getter = dlsym (RTLD_DEFAULT, "hymalloc_diagnostic_take_events");
  if (traced)
    take_events = provider ("hymalloc_diagnostic_take_events", expected);
  else if (getter != NULL)
    fail ("unexpected instrumented library");
  if (atexit (finish) != 0)
    fail ("atexit");
  fprintf (stderr, "DIAG_VERIFY profile=%s libc=2.44 traced=%d\n", profile, traced);
  fflush (stderr);
  if (take_events != NULL)
    take_events ();
  return actual_main (argc, argv, envp);
}

int
__libc_start_main (main_fn main_function, int argc, char **argv,
                   void (*init) (void), void (*fini) (void),
                   void (*rtld_fini) (void), void *stack_end)
{
  typedef int (*start_fn) (main_fn, int, char **, void (*) (void),
                          void (*) (void), void (*) (void), void *);
  start_fn next = dlsym (RTLD_NEXT, "__libc_start_main");
  if (next == NULL)
    {
      static const char message[] = "DIAG_ERROR libc start\n";
      ssize_t written = write (2, message, sizeof message - 1);
      (void) written;
      _exit (117);
    }
  actual_main = main_function;
  return next (wrapped_main, argc, argv, init, fini, rtld_fini, stack_end);
}

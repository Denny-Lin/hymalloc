/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   Benchmark-only startup verification. No malloc/free wrappers are installed.
   The main wrapper runs after constructors, verifies the provider of every
   allocation interface, then starts any explicitly selected maintenance
   thread. All profiles load this same verifier. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <gnu/libc-version.h>
#include <inttypes.h>
#include <malloc.h>
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

typedef int (*main_function) (int, char **, char **);
static main_function application_main;
static const char *profile;
static atomic_int background_started;
static atomic_ulong trims;
static void (*google_background) (void);

static void
fail (const char *message)
{
  fprintf (stderr, "BENCH_VERIFY_ERROR %s\n", message);
  fflush (stderr);
  _exit (117);
}

static const char *
required (const char *name)
{
  const char *value = getenv (name);
  if (value == NULL || value[0] == 0)
    fail (name);
  return value;
}

static void *
symbol (const char *name)
{
  dlerror ();
  void *address = dlsym (RTLD_DEFAULT, name);
  if (address == NULL || dlerror () != NULL)
    fail (name);
  return address;
}

static void
provider (const char *name, const char *expected)
{
  Dl_info info;
  struct stat actual, wanted;
  if (dladdr (symbol (name), &info) == 0 || info.dli_fname == NULL
      || stat (info.dli_fname, &actual) != 0 || stat (expected, &wanted) != 0
      || actual.st_dev != wanted.st_dev || actual.st_ino != wanted.st_ino)
    {
      fprintf (stderr, "BENCH_VERIFY_ERROR provider mismatch: %s\n", name);
      fflush (stderr);
      _exit (117);
    }
}

static void *
maintenance (void *unused)
{
  (void) unused;
  atomic_store_explicit (&background_started, 1, memory_order_release);
  if (google_background != NULL)
    {
      google_background ();
      fail ("Google background function returned");
    }
  struct timespec next;
  if (clock_gettime (CLOCK_MONOTONIC, &next) != 0)
    fail ("trim clock");
  for (;;)
    {
      next.tv_sec++;
      int status;
      do
        status = clock_nanosleep (CLOCK_MONOTONIC, TIMER_ABSTIME, &next, NULL);
      while (status == EINTR);
      if (status != 0)
        fail ("trim sleep");
      malloc_trim (0);
      atomic_fetch_add_explicit (&trims, 1, memory_order_relaxed);
      struct timespec now;
      if (clock_gettime (CLOCK_MONOTONIC, &now) != 0)
        fail ("trim clock");
      /* Skip missed ticks instead of doing a burst of catch-up trims. */
      while (next.tv_sec < now.tv_sec
             || (next.tv_sec == now.tv_sec && next.tv_nsec <= now.tv_nsec))
        next.tv_sec++;
      next.tv_sec--;
    }
  return NULL;
}

static void
finish (void)
{
  fprintf (stderr, "BENCH_FINISH profile=%s trims=%lu\n", profile,
           atomic_load_explicit (&trims, memory_order_relaxed));
}

static int
wrapped_main (int argc, char **argv, char **envp)
{
  profile = required ("BENCH_PROFILE");
  int google = strcmp (profile, "google") == 0
               || strcmp (profile, "google-bg") == 0;
  int jemalloc = strcmp (profile, "jemalloc") == 0;
  int mimalloc = strcmp (profile, "mimalloc") == 0;
  int hymalloc = strcmp (profile, "hymalloc-1") == 0
                 || strcmp (profile, "hymalloc-5") == 0;
  int trim = strcmp (profile, "glibc-trim") == 0;
  if (!google && !jemalloc && !mimalloc && !hymalloc && !trim
      && strcmp (profile, "glibc") != 0
      && strcmp (profile, "glibc-same") != 0)
    fail ("unknown profile");
  const char *expected = required ("BENCH_PROVIDER");
  static const char *const names[] = {
    "malloc", "free", "calloc", "realloc", "posix_memalign",
    "aligned_alloc", "malloc_usable_size"
  };
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
    provider (names[i], expected);
  provider ("gnu_get_libc_version", required ("BENCH_LIBC"));
  if (strcmp (gnu_get_libc_version (), "2.44") != 0)
    fail ("glibc version");
  /* Force real initialization even for programs such as /bin/true. */
  void *(*allocate) (size_t) = symbol ("malloc");
  void (*deallocate) (void *) = symbol ("free");
  volatile unsigned char *p = allocate (256);
  if (p == NULL)
    fail ("initial allocation");
  p[0] = 1;
  deallocate ((void *) p);

  int per_cpu = -1, needs_background = -1, mi_version = -1, je_bg = -1;
  uint64_t release_rate = 0;
  int64_t short_ns = -1, long_ns = -1;
  long long je_dirty = -1, je_muzzy = -1;
  const char *je_version = "-";
  if (google)
    {
      static const char *const getters[] = {
        "bench_google_per_cpu_active", "bench_google_needs_background",
        "bench_google_release_rate", "bench_google_short_ns",
        "bench_google_long_ns", "bench_google_background"
      };
      for (size_t i = 0; i < sizeof getters / sizeof getters[0]; i++)
        provider (getters[i], expected);
      int (*cpu) (void) = symbol (getters[0]);
      int (*needed) (void) = symbol (getters[1]);
      uint64_t (*rate) (void) = symbol (getters[2]);
      int64_t (*short_interval) (void) = symbol (getters[3]);
      int64_t (*long_interval) (void) = symbol (getters[4]);
      per_cpu = cpu ();
      needs_background = needed ();
      release_rate = rate ();
      short_ns = short_interval ();
      long_ns = long_interval ();
      if (per_cpu != 1 || needs_background != 1
          || short_ns <= 0 || long_ns <= 0)
        fail ("Google per-CPU or extension unavailable");
      if (strcmp (profile, "google-bg") == 0)
        google_background = symbol (getters[5]);
    }
  if (jemalloc)
    {
      provider ("mallctl", expected);
      int (*mallctl_fn) (const char *, void *, size_t *, void *, size_t)
        = symbol ("mallctl");
      size_t length = sizeof je_version;
      if (mallctl_fn ("version", &je_version, &length, NULL, 0) != 0
          || strncmp (je_version, "5.4.0", 5) != 0)
        fail ("jemalloc version");
      _Bool enabled = 0;
      length = sizeof enabled;
      if (mallctl_fn ("opt.background_thread", &enabled, &length, NULL, 0) != 0)
        fail ("jemalloc background setting");
      je_bg = enabled;
      ssize_t dirty, muzzy;
      length = sizeof dirty;
      if (mallctl_fn ("opt.dirty_decay_ms", &dirty, &length, NULL, 0) != 0)
        fail ("jemalloc dirty setting");
      length = sizeof muzzy;
      if (mallctl_fn ("opt.muzzy_decay_ms", &muzzy, &length, NULL, 0) != 0)
        fail ("jemalloc muzzy setting");
      je_dirty = dirty;
      je_muzzy = muzzy;
    }
  if (mimalloc)
    {
      provider ("mi_version", expected);
      int (*version) (void) = symbol ("mi_version");
      mi_version = version ();
      if (mi_version != 30703)
        fail ("mimalloc version");
    }
  int background = trim || google_background != NULL;
  if (trim)
    provider ("malloc_trim", expected);
  if (background)
    {
      pthread_t thread;
      if (pthread_create (&thread, NULL, maintenance, NULL) != 0
          || pthread_detach (thread) != 0)
        fail ("background thread creation");
      struct timespec start, now;
      if (clock_gettime (CLOCK_MONOTONIC, &start) != 0)
        fail ("background start clock");
      while (!atomic_load_explicit (&background_started, memory_order_acquire))
        {
          sched_yield ();
          if (clock_gettime (CLOCK_MONOTONIC, &now) != 0
              || now.tv_sec - start.tv_sec > 5)
            fail ("background thread did not start");
        }
    }
  if (atexit (finish) != 0)
    fail ("atexit");
  fprintf (stderr, "BENCH_VERIFY profile=%s libc=%s per_cpu=%d background=%d"
           " release_rate=%" PRIu64 " short_ns=%" PRId64 " long_ns=%" PRId64
           " je_version=%s je_bg=%d je_dirty_ms=%lld je_muzzy_ms=%lld mi_version=%d\n",
           profile, gnu_get_libc_version (), per_cpu, background, release_rate,
           short_ns, long_ns, je_version, je_bg, je_dirty, je_muzzy, mi_version);
  fflush (stderr);
  return application_main (argc, argv, envp);
}

int
__libc_start_main (main_function main_fn, int argc, char **argv,
                   void (*init) (void), void (*fini) (void),
                   void (*rtld_fini) (void), void *stack_end)
{
  typedef int (*start_function) (main_function, int, char **,
                                void (*) (void), void (*) (void),
                                void (*) (void), void *);
  start_function start = dlsym (RTLD_NEXT, "__libc_start_main");
  if (start == NULL)
    {
      static const char message[] = "BENCH_VERIFY_ERROR libc start\n";
      /* Best-effort diagnostic; failure must still exit before main. */
      ssize_t written = write (2, message, sizeof message - 1);
      (void) written;
      _exit (117);
    }
  application_main = main_fn;
  return start (wrapped_main, argc, argv, init, fini, rtld_fini, stack_end);
}

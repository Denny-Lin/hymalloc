/* Check errno on first use and reuse of arenas after thread exit.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <limits.h>
#include <pthread.h>
#include <stdint.h>

static pthread_key_t application_key;
static int destructor_calls;

static void
application_destructor (void *arg)
{
  uintptr_t remaining = (uintptr_t) arg;
  free (xmalloc (16 << 10));
  destructor_calls++;
  if (remaining > 1)
    CHECK (pthread_setspecific (application_key, (void *) (remaining - 1))
	   == 0);
}

static void *
worker (void *unused)
{
  (void) unused;
  free (xmalloc (16 << 10));
  CHECK (pthread_setspecific (application_key,
			      (void *) (uintptr_t) PTHREAD_DESTRUCTOR_ITERATIONS)
	 == 0);
  return NULL;
}

int
main (int argc, char **argv)
{
  /* Re-exec with verbose output enabled.  If initializing the allocator
     writes to the closed stderr, that write must not change free's errno.  */
  if (argc == 1)
    {
      CHECK (setenv ("HYMALLOC_VERBOSE", "1", 1) == 0);
      execl ("/proc/self/exe", argv[0], "first-free", (char *) NULL);
      FAIL ("exec: %s", strerror (errno));
    }

  int saved_stderr = dup (STDERR_FILENO);
  CHECK (saved_stderr >= 0);
  CHECK (close (STDERR_FILENO) == 0);
  errno = EDOM;
  free (NULL);
  int err = errno;
  CHECK (dup2 (saved_stderr, STDERR_FILENO) == STDERR_FILENO);
  CHECK (close (saved_stderr) == 0);
  CHECK (err == EDOM);
  check_hymalloc ();

  /* The application destructor runs after hymalloc's and allocates in
     every iteration.  Sequential workers can still reuse one arena.  */
  enum { WORKERS = 12 };
  free (xmalloc (16 << 10));
  CHECK (mallopt (M_ARENA_MAX, 32) == 1);
  CHECK (pthread_key_create (&application_key, application_destructor) == 0);
  int before = count_arenas ();
  for (int i = 0; i < WORKERS; i++)
    {
      pthread_t thread;
      CHECK (pthread_create (&thread, NULL, worker, NULL) == 0);
      CHECK (pthread_join (thread, NULL) == 0);
    }
  CHECK (destructor_calls == WORKERS * PTHREAD_DESTRUCTOR_ITERATIONS);
  int after = count_arenas ();
  if (after > before + 1)
    FAIL ("arenas grew from %d to %d", before, after);
  CHECK (pthread_key_delete (application_key) == 0);
  return 0;
}

/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   fork does not hang while another thread holds the lock of the list of
   stdio streams and allocates, as glibc bug 19431 did.  fork takes that
   lock itself after the fork handlers have run; if the handler of the
   library had locked the arenas first, fork would wait for the lock and
   the other thread for an arena.  */

#include "test.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <sys/wait.h>

extern void _IO_list_lock (void);
extern void _IO_list_unlock (void);

static atomic_bool stop;

static void *
worker (void *arg)
{
  while (!atomic_load (&stop))
    {
      _IO_list_lock ();
      for (int i = 0; i < 100; i++)
	free (malloc (i * 37 % 5000 + 1));
      _IO_list_unlock ();
    }
  return arg;
}

static void *
open_stream (void *arg)
{
  FILE *f = fopen ("/dev/null", "w");
  CHECK (f != NULL && fclose (f) == 0);
  return arg;
}

int
main (void)
{
  check_hymalloc ();
  alarm (30);

  pthread_t t;
  CHECK (pthread_create (&t, NULL, worker, NULL) == 0);
  for (int i = 0; i < 500; i++)
    {
      pid_t pid = fork ();
      CHECK (pid >= 0);
      if (pid == 0)
	{
	  /* The child can allocate and open streams.  */
	  free (malloc (100000));
	  FILE *f = fopen ("/dev/null", "w");
	  if (f == NULL || fclose (f) != 0)
	    _exit (1);
	  _exit (0);
	}
      int status;
      CHECK (waitpid (pid, &status, 0) == pid);
      CHECK (WIFEXITED (status) && WEXITSTATUS (status) == 0);
    }
  atomic_store (&stop, true);
  CHECK (pthread_join (t, NULL) == 0);

  /* The parent released the lock: another thread can take it.  */
  CHECK (pthread_create (&t, NULL, open_stream, NULL) == 0);
  CHECK (pthread_join (t, NULL) == 0);
  return 0;
}

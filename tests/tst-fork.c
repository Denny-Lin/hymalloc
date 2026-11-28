/* fork while other threads allocate: the child can allocate, and
   nothing deadlocks.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "test.h"
#include <pthread.h>
#include <signal.h>
#include <sys/wait.h>

static volatile int stop;

static void *
worker (void *arg)
{
  size_t n = (size_t) arg;
  while (!stop)
    {
      void *p = malloc (n);
      CHECK (p != NULL);
      memset (p, 1, n);
      free (p);
      n = n * 7 % 200000 + 1;
    }
  return NULL;
}

int
main (void)
{
  check_hymalloc ();
  alarm (120);

  pthread_t t[8];
  for (size_t i = 0; i < 8; i++)
    CHECK (pthread_create (&t[i], NULL, worker, (void *) (i * 1000 + 1)) == 0);

  for (int i = 0; i < 300; i++)
    {
      pid_t pid = fork ();
      CHECK (pid >= 0);
      if (pid == 0)
	{
	  for (size_t n = 1; n < (1 << 22); n *= 2)
	    {
	      void *p = malloc (n);
	      if (p == NULL)
		_exit (2);
	      memset (p, 2, n);
	      free (p);
	    }
	  _exit (0);
	}
      int status;
      CHECK (waitpid (pid, &status, 0) == pid);
      if (!WIFEXITED (status) || WEXITSTATUS (status) != 0)
	FAIL ("child %d ended with status %#x", i, status);
    }

  stop = 1;
  for (int i = 0; i < 8; i++)
    CHECK (pthread_join (t[i], NULL) == 0);
  return 0;
}

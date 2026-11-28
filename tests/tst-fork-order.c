/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   fork does not hang when a fork handler that another library
   registered in its constructor allocates memory.  The library locks
   malloc for fork in a handler of its own; if that one ran first, the
   allocation would wait for a lock that its own thread holds.  */

#include "test.h"
#include <pthread.h>
#include <sys/wait.h>

extern int fork_order_prepared (void);

static void *
worker (void *arg)
{
  for (int i = 0; i < 100000; i++)
    free (malloc (i % 5000 + 1));
  return arg;
}

int
main (void)
{
  check_hymalloc ();
  alarm (30);

  pthread_t t;
  CHECK (pthread_create (&t, NULL, worker, NULL) == 0);
  for (int i = 0; i < 20; i++)
    {
      pid_t pid = fork ();
      CHECK (pid >= 0);
      if (pid == 0)
	{
	  free (malloc (100000));
	  _exit (0);
	}
      int status;
      CHECK (waitpid (pid, &status, 0) == pid);
      CHECK (WIFEXITED (status) && WEXITSTATUS (status) == 0);
    }
  CHECK (pthread_join (t, NULL) == 0);
  CHECK (fork_order_prepared () == 20);
  return 0;
}

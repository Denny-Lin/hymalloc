/* The C++ library comes with a library that is loaded later, where other
   libraries cannot see it, or is a part of that one.  An exception still has to
   reach the caller, and the handler of that library has to be called.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include <dlfcn.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/wait.h>
#include <unistd.h>

/* Load both libraries, in one order or the other, and use them.  */
static int
both (int order)
{
  const char *const names[] = { "libcxx-static.so", "libcxx-dlopen.so" };
  int (*run[2]) (size_t);
  for (int i = 0; i < 2; i++)
    {
      void *h = dlopen (names[i ^ order], RTLD_NOW | RTLD_LOCAL);
      if (h == NULL)
	{
	  puts (dlerror ());
	  return 1;
	}
      run[i] = (int (*) (size_t)) dlsym (h, "run");
      for (int j = 0; j <= i; j++)
	{
	  int a = run[j] (100), b = run[j] (SIZE_MAX - 100);
	  if (a != 7 || b != 42)
	    {
	      printf ("%s of 2, order %d: %d %d\n", names[j ^ order], order, a, b);
	      return 1;
	    }
	}
    }
  return 0;
}

int
main (void)
{
  alarm (300);
  for (int order = 0; order < 2; order++)
    {
      fflush (stdout);
      pid_t child = fork ();
      int status = 1;
      if (child == 0)
	return both (order);
      if (child < 0 || waitpid (child, &status, 0) != child || status != 0)
	{
	  printf ("order %d: status %d\n", order, status);
	  return 1;
	}
    }
  return 0;
}

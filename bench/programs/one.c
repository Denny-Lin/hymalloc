/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   one LIBRARY TUNABLES INPUT OUTPUT PROGRAM ARGS...: run PROGRAM with
   LIBRARY preloaded and print its seconds, peak resident KiB, CPU
   seconds, minor faults and wait status.  Small and static, because the
   peak of a new process starts at that of the one that started it.  */

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int
main (int argc, char **argv)
{
  if (argc < 6)
    return 2;
  struct timespec a, b;
  struct rusage u;
  int status;
  clock_gettime (CLOCK_MONOTONIC, &a);
  pid_t p = fork ();
  if (p < 0)
    return 3;
  if (p == 0)
    {
      int in = open (argv[3], O_RDONLY);
      int out = open (argv[4], O_WRONLY | O_CREAT | O_TRUNC, 0600);
      if (in < 0 || out < 0 || dup2 (in, 0) < 0 || dup2 (out, 1) < 0
	  || dup2 (out, 2) < 0)
	_exit (126);
      setenv ("LD_PRELOAD", argv[1], 1);
      setenv ("GLIBC_TUNABLES", argv[2], 1);
      setenv ("HYMALLOC_VERBOSE", "1", 1);
      execv (argv[5], argv + 5);
      _exit (127);
    }
  if (wait4 (p, &status, 0, &u) != p)
    return 4;
  clock_gettime (CLOCK_MONOTONIC, &b);
  printf ("%.4f %ld %.3f %ld %d\n",
	  b.tv_sec - a.tv_sec + (b.tv_nsec - a.tv_nsec) / 1e9, u.ru_maxrss,
	  u.ru_utime.tv_sec + u.ru_stime.tv_sec
	  + (u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1e6,
	  u.ru_minflt, status);
  return 0;
}

/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   measure INPUT OUTPUT ERROR PROGRAM ARGS...
   A small static parent, so inherited parent RSS does not dominate a child.
   The caller supplies the child's environment. It starts a process group and
   kills the whole group on timeout. Output files belong to one invocation. */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

int
main (int argc, char **argv)
{
  if (argc < 5)
    return 2;
  struct timespec start, end;
  if (clock_gettime (CLOCK_MONOTONIC, &start) != 0)
    return 3;
  pid_t pid = fork ();
  if (pid < 0)
    return 4;
  if (pid == 0)
    {
      for (int i = 0; i < 3; i++)
        {
          int fd = open (argv[i + 1], i == 0 ? O_RDONLY
                         : O_WRONLY | O_CREAT | O_TRUNC, 0600);
          if (fd < 0 || dup2 (fd, i) < 0)
            _exit (126);
          if (fd != i)
            close (fd);
        }
      execv (argv[4], argv + 4);
      _exit (127);
    }
  int status;
  struct rusage usage;
  pid_t waited;
  do
    waited = wait4 (pid, &status, 0, &usage);
  while (waited < 0 && errno == EINTR);
  if (waited != pid || clock_gettime (CLOCK_MONOTONIC, &end) != 0)
    return 5;
  double elapsed = end.tv_sec - start.tv_sec
                   + (end.tv_nsec - start.tv_nsec) / 1e9;
  double cpu = usage.ru_utime.tv_sec + usage.ru_stime.tv_sec
               + (usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
  printf ("{\"elapsed_s\":%.9f,\"cpu_s\":%.9f,\"max_rss_kb\":%ld,"
          "\"minor_faults\":%ld,\"wait_status\":%d}\n",
          elapsed, cpu, usage.ru_maxrss, usage.ru_minflt, status);
  return 0;
}

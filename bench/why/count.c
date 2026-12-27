/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   count LIBRARY PROGRAM ARGUMENT...: run PROGRAM with LIBRARY several times,
   without its output, and print what the processor counted in user space: the
   least of 3 runs for each event, or -1 if it does not count.  With FEW in the
   environment only instructions and cycles.  */

#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/perf_event.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#define CACHE(c, r) \
  (PERF_COUNT_HW_CACHE_##c | PERF_COUNT_HW_CACHE_OP_READ << 8 \
   | PERF_COUNT_HW_CACHE_RESULT_##r << 16)
static const struct { const char *name; uint32_t type; uint64_t config; } e[] = {
  { "instructions", PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS },
  { "cycles", PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES },
  { "branch-misses", PERF_TYPE_HARDWARE, PERF_COUNT_HW_BRANCH_MISSES },
  { "L1d-misses", PERF_TYPE_HW_CACHE, CACHE (L1D, MISS) },
  { "dTLB-misses", PERF_TYPE_HW_CACHE, CACHE (DTLB, MISS) },
  { "L1i-misses", PERF_TYPE_HW_CACHE, CACHE (L1I, MISS) },
};

int
main (int argc, char **argv)
{
  if (argc < 3)
    return 2;
  for (unsigned i = 0; i < (getenv ("FEW") != NULL ? 2 : sizeof e / sizeof e[0]); i++)
    {
      long long least = -1;
      for (int run = 0; run < 3; run++)
	{
	  int go[2];
	  if (pipe (go) != 0)
	    return 1;
	  pid_t child = fork ();
	  if (child == 0)
	    {
	      char c;
	      int null = open ("/dev/null", O_RDWR);
	      close (go[1]);
	      if (read (go[0], &c, 1) != 1)
		_exit (1);
	      dup2 (null, 0);
	      dup2 (null, 1);
	      dup2 (null, 2);
	      setenv ("LD_PRELOAD", argv[1], 1);
	      execv (argv[2], argv + 2);
	      _exit (127);
	    }
	  close (go[0]);
	  struct perf_event_attr a;
	  memset (&a, 0, sizeof a);
	  a.size = sizeof a;
	  a.type = e[i].type;
	  a.config = e[i].config;
	  a.disabled = a.enable_on_exec = a.inherit = 1;
	  a.exclude_kernel = a.exclude_hv = 1;
	  int fd = syscall (SYS_perf_event_open, &a, child, -1, -1, 0);
	  if (write (go[1], "", 1) != 1)
	    return 1;
	  close (go[1]);
	  int status;
	  waitpid (child, &status, 0);
	  if (status != 0)
	    return 1;
	  long long n;
	  if (fd >= 0 && read (fd, &n, sizeof n) == sizeof n
	      && (least < 0 || n < least))
	    least = n;
	  if (fd >= 0)
	    close (fd);
	}
      printf (" %s %lld", e[i].name, least);
    }
  printf ("\n");
  return 0;
}

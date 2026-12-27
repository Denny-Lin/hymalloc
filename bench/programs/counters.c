/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   counters: tell which hardware counters this machine has, and how much
   two counts of the same work differ.  Other programs do not disturb the
   number of instructions, as they do the time.  */

#include <errno.h>
#include <linux/perf_event.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

static void
work (void)
{
  volatile unsigned long x = 0;
  for (int i = 0; i < 10000000; i++)
    x = x + i;
}

int
main (void)
{
  static const struct { const char *name; unsigned long event; } events[] = {
    { "instructions", PERF_COUNT_HW_INSTRUCTIONS },
    { "cycles", PERF_COUNT_HW_CPU_CYCLES },
    { "cache-misses", PERF_COUNT_HW_CACHE_MISSES },
  };
  for (unsigned i = 0; i < sizeof events / sizeof events[0]; i++)
    {
      struct perf_event_attr a;
      memset (&a, 0, sizeof a);
      a.size = sizeof a;
      a.type = PERF_TYPE_HARDWARE;
      a.config = events[i].event;
      a.disabled = 1;
      a.exclude_kernel = 1;
      a.exclude_hv = 1;
      int fd = syscall (SYS_perf_event_open, &a, 0, -1, -1, 0);
      if (fd < 0)
	{
	  printf ("%s: no (%s)\n", events[i].name, strerror (errno));
	  continue;
	}
      printf ("%s:", events[i].name);
      for (int k = 0; k < 5; k++)
	{
	  long long n = -1;
	  ioctl (fd, PERF_EVENT_IOC_RESET, 0);
	  ioctl (fd, PERF_EVENT_IOC_ENABLE, 0);
	  work ();
	  ioctl (fd, PERF_EVENT_IOC_DISABLE, 0);
	  if (read (fd, &n, sizeof n) != sizeof n)
	    n = -1;
	  printf (" %lld", n);
	}
      printf ("\n");
      close (fd);
    }
  return 0;
}

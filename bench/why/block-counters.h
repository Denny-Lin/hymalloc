/* Optional counters for the timed read loops of blocks.c.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#ifndef BLOCK_COUNTERS_H
#define BLOCK_COUNTERS_H

#include <errno.h>
#include <inttypes.h>
#include <linux/perf_event.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

struct block_counter
{
  const char *name;
  uint32_t type;
  uint64_t config;
  int fd, error;
  struct
  {
    uint64_t value, enabled, running;
  } data;
};

/* Independent events can be multiplexed.  Preserve enabled and running time
   instead of treating an unscheduled event as a count of zero.  The cache
   events are generic requests: a CPU or virtual machine may not provide them. */
static struct block_counter block_counters[] = {
  { .name = "cycles", .type = PERF_TYPE_HARDWARE,
    .config = PERF_COUNT_HW_CPU_CYCLES, .fd = -1 },
  { .name = "instructions", .type = PERF_TYPE_HARDWARE,
    .config = PERF_COUNT_HW_INSTRUCTIONS, .fd = -1 },
  { .name = "cache-misses", .type = PERF_TYPE_HARDWARE,
    .config = PERF_COUNT_HW_CACHE_MISSES, .fd = -1 },
  { .name = "l1d-read-misses", .type = PERF_TYPE_HW_CACHE,
    .config = (PERF_COUNT_HW_CACHE_L1D
               | (PERF_COUNT_HW_CACHE_OP_READ << 8)
               | (PERF_COUNT_HW_CACHE_RESULT_MISS << 16)), .fd = -1 },
  { .name = "dtlb-read-misses", .type = PERF_TYPE_HW_CACHE,
    .config = (PERF_COUNT_HW_CACHE_DTLB
               | (PERF_COUNT_HW_CACHE_OP_READ << 8)
               | (PERF_COUNT_HW_CACHE_RESULT_MISS << 16)), .fd = -1 },
};

/* Called after allocation, prefill and the memory snapshot.  Do not print
   here: stdio may allocate memory and change the layout being measured.
   The few user instructions that enable separate events precede the loop;
   the events exclude kernel and hypervisor execution. */
static void
block_counters_begin (void)
{
  int saved_errno = errno;
  for (size_t i = 0; i < sizeof block_counters / sizeof block_counters[0]; i++)
    {
      struct block_counter *c = &block_counters[i];
      struct perf_event_attr a = {
        .size = sizeof a,
        .type = c->type,
        .config = c->config,
        .disabled = 1,
        .exclude_kernel = 1,
        .exclude_hv = 1,
        .read_format = (PERF_FORMAT_TOTAL_TIME_ENABLED
                        | PERF_FORMAT_TOTAL_TIME_RUNNING),
      };
      c->fd = syscall (SYS_perf_event_open, &a, 0, -1, -1,
                       PERF_FLAG_FD_CLOEXEC);
      if (c->fd < 0)
        c->error = errno;
      else if (ioctl (c->fd, PERF_EVENT_IOC_RESET, 0) < 0
               || ioctl (c->fd, PERF_EVENT_IOC_ENABLE, 0) < 0)
        {
          c->error = errno;
          close (c->fd);
          c->fd = -1;
        }
    }
  errno = saved_errno;
}

/* Called after the ending clock read, before result checks or printing. */
static void
block_counters_end (void)
{
  int saved_errno = errno;
  /* Stop all events before reading or reporting any of them. */
  for (size_t i = 0; i < sizeof block_counters / sizeof block_counters[0]; i++)
    {
      struct block_counter *c = &block_counters[i];
      if (c->fd >= 0 && ioctl (c->fd, PERF_EVENT_IOC_DISABLE, 0) < 0)
        c->error = errno;
    }
  for (size_t i = 0; i < sizeof block_counters / sizeof block_counters[0]; i++)
    {
      struct block_counter *c = &block_counters[i];
      if (c->fd < 0)
        continue;
      if (c->error == 0)
        {
          ssize_t n;
          do
            n = read (c->fd, &c->data, sizeof c->data);
          while (n < 0 && errno == EINTR);
          if (n != (ssize_t) sizeof c->data)
            c->error = n < 0 ? errno : EIO;
          else if (c->data.running == 0 || c->data.enabled == 0
                   || c->data.running > c->data.enabled)
            c->error = ENODATA;
        }
      close (c->fd);
      c->fd = -1;
    }
  for (size_t i = 0; i < sizeof block_counters / sizeof block_counters[0]; i++)
    {
      struct block_counter *c = &block_counters[i];
      if (c->error != 0)
        fprintf (stderr, "counter,%s,unavailable,%d\n", c->name, c->error);
      else
        fprintf (stderr, "counter,%s,%" PRIu64 ",%" PRIu64 ",%" PRIu64 "\n",
                 c->name, c->data.value, c->data.enabled, c->data.running);
    }
  errno = saved_errno;
}

#endif

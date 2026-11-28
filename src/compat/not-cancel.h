/* System calls that are not cancellation points.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#ifndef _HYMALLOC_NOT_CANCEL_H
#define _HYMALLOC_NOT_CANCEL_H

#include <errno.h>
#include <fcntl.h>
#include <sys/syscall.h>
#include <sys/types.h>
#include <unistd.h>

#define __open_nocancel(path, ...) \
  ((int) syscall (SYS_openat, AT_FDCWD, (path), __VA_ARGS__))
#define __open64_nocancel __open_nocancel
#define __read_nocancel(fd, buf, n) \
  ((ssize_t) syscall (SYS_read, (fd), (buf), (n)))
#define __pread64_nocancel(fd, buf, n, offset) \
  ((ssize_t) syscall (SYS_pread64, (fd), (buf), (n), (offset)))
#define __close_nocancel(fd) ((int) syscall (SYS_close, (fd)))

static inline void
__close_nocancel_nostatus (int fd)
{
  int err = errno;
  syscall (SYS_close, fd);
  errno = err;
}

static inline ssize_t
__getrandom_nocancel_nostatus_direct (void *buf, size_t n, unsigned int flags)
{
  int err = errno;
  ssize_t ret = syscall (SYS_getrandom, buf, n, flags);
  errno = err;
  return ret;
}

#endif

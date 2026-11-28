/* The locks of malloc: a lock word that is 0 when free, 1 when held and
   2 when held with waiters, as the low-level locks of glibc.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#ifndef _HYMALLOC_LIBC_LOCK_H
#define _HYMALLOC_LIBC_LOCK_H

#include <errno.h>
#include <linux/futex.h>
#include <sys/syscall.h>
#include <unistd.h>

typedef int hymalloc_lock_t;

#define _LIBC_LOCK_INITIALIZER 0
#define __libc_lock_define(CLASS, NAME) CLASS hymalloc_lock_t NAME;
#define __libc_lock_define_initialized(CLASS, NAME) \
  CLASS hymalloc_lock_t NAME = _LIBC_LOCK_INITIALIZER;
#define __libc_lock_init(NAME) ((void) ((NAME) = _LIBC_LOCK_INITIALIZER))
#define __libc_lock_lock(NAME) hymalloc_lock (&(NAME))
#define __libc_lock_unlock(NAME) hymalloc_unlock (&(NAME))
#define __libc_lock_trylock(NAME) hymalloc_trylock (&(NAME))

static void __attribute__ ((noinline, cold))
hymalloc_lock_wait (hymalloc_lock_t *lock)
{
  int err = errno;
  while (__atomic_exchange_n (lock, 2, __ATOMIC_ACQUIRE) != 0)
    syscall (SYS_futex, lock, FUTEX_WAIT_PRIVATE, 2, NULL);
  errno = err;
}

static void __attribute__ ((noinline, cold))
hymalloc_lock_wake (hymalloc_lock_t *lock)
{
  int err = errno;
  syscall (SYS_futex, lock, FUTEX_WAKE_PRIVATE, 1);
  errno = err;
}

static inline void
hymalloc_lock (hymalloc_lock_t *lock)
{
  int expected = 0;
  if (!__atomic_compare_exchange_n (lock, &expected, 1, 0, __ATOMIC_ACQUIRE,
				    __ATOMIC_RELAXED))
    hymalloc_lock_wait (lock);
}

static inline void
hymalloc_unlock (hymalloc_lock_t *lock)
{
  if (__atomic_exchange_n (lock, 0, __ATOMIC_RELEASE) != 1)
    hymalloc_lock_wake (lock);
}

/* Return 0 if the lock was taken.  */
static inline int
hymalloc_trylock (hymalloc_lock_t *lock)
{
  int expected = 0;
  return !__atomic_compare_exchange_n (lock, &expected, 1, 0,
				       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

#endif

/* The atomic operations that malloc uses, from the GCC builtins.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#ifndef _HYMALLOC_ATOMIC_H
#define _HYMALLOC_ATOMIC_H

#define atomic_load_relaxed(mem) __atomic_load_n ((mem), __ATOMIC_RELAXED)
#define atomic_store_relaxed(mem, val) \
  __atomic_store_n ((mem), (val), __ATOMIC_RELAXED)
#define atomic_fetch_add_relaxed(mem, operand) \
  __atomic_fetch_add ((mem), (operand), __ATOMIC_RELAXED)
#define atomic_write_barrier() __atomic_thread_fence (__ATOMIC_RELEASE)

/* Store NEWVAL in *MEM if it is OLDVAL; return zero if it was stored.  */
#define atomic_compare_and_exchange_bool_acq(mem, newval, oldval)	      \
  ({ __typeof (*(mem)) __atomic_old = (oldval);				      \
     !__atomic_compare_exchange_n ((mem), &__atomic_old, (newval), 0,	      \
				   __ATOMIC_ACQUIRE, __ATOMIC_RELAXED); })

/* Store VALUE in *MEM if it is larger.  */
#define atomic_max(mem, value)						      \
  do {									      \
    __typeof (*(mem)) __atomic_val = (value);				      \
    __typeof (*(mem)) __atomic_cur = atomic_load_relaxed (mem);		      \
    while (__atomic_cur < __atomic_val					      \
	   && !__atomic_compare_exchange_n ((mem), &__atomic_cur,	      \
					    __atomic_val, 1,		      \
					    __ATOMIC_RELAXED,		      \
					    __ATOMIC_RELAXED))		      \
      ;									      \
  } while (0)

#endif

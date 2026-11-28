/* The internal <malloc.h> of glibc.
   Based on include/malloc.h of glibc,
   Copyright (C) Free Software Foundation, Inc.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */
#ifndef _MALLOC_H
/* glibc 2.34 does not yet define this attribute used by malloc/malloc.h.  */
# ifndef __attribute_alloc_align__
#  if __GNUC_PREREQ (4, 9)
#   define __attribute_alloc_align__(params) __attribute__ ((__alloc_align__ params))
#  else
#   define __attribute_alloc_align__(params)
#  endif
# endif
#include <malloc/malloc.h>
struct malloc_state;
typedef struct malloc_state *mstate;
#endif

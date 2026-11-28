/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */
#ifndef _HYMALLOC_SETVMANAME_H
#define _HYMALLOC_SETVMANAME_H
#include <stddef.h>
/* glibc names its mappings only when glibc.mem.decorate_maps is set,
   which is off by default; the library does not name them.  */
static inline void
__set_vma_name (void *start, size_t len, const char *name)
{
  (void) start;
  (void) len;
  (void) name;
}
#endif

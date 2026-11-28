/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */
#ifndef _HYMALLOC_LDSODEFS_H
#define _HYMALLOC_LDSODEFS_H
#include <stddef.h>
/* The page size, set when the library is set up.  */
extern size_t hymalloc_dl_pagesize attribute_hidden;
#define GLRO(name) hymalloc_##name
#endif

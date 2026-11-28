/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */
#ifndef _HYMALLOC_SHLIB_COMPAT_H
#define _HYMALLOC_SHLIB_COMPAT_H
/* The library provides no symbols for compatibility with old versions
   of glibc.  */
#define SHLIB_COMPAT(lib, introduced, obsoleted) 0
#endif

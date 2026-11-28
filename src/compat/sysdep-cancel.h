/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */
#ifndef _HYMALLOC_SYSDEP_CANCEL_H
#define _HYMALLOC_SYSDEP_CANCEL_H
#include <sys/single_threaded.h>
#define SINGLE_THREAD_P (__libc_single_threaded != 0)
#endif

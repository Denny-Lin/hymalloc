/* Settings for building the malloc of the GNU C Library as a library
   of its own.  This file is included before any other.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#ifndef _HYMALLOC_PRELUDE_H
#define _HYMALLOC_PRELUDE_H

#define _GNU_SOURCE 1
#include <features.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>

/* Build malloc.c as it is built for libc.  */
#define IS_IN(lib) HYMALLOC_IS_IN_##lib
#define HYMALLOC_IS_IN_libc 1

#define attribute_hidden __attribute__ ((visibility ("hidden")))
#define attribute_relro
#define attribute_tls_model_ie __attribute__ ((tls_model ("initial-exec")))
#define weak_function __attribute__ ((weak))
#define libc_hidden_proto(name, ...)
#define libc_hidden_def(name)
#define __set_errno(val) (errno = (val))

/* malloc.c makes __libc_malloc and the other entry points the public
   functions with these aliases.  The library defines the public
   functions itself instead, in hymalloc.c, so that each one sets up the
   library and the calling thread first.  */
#define strong_alias(name, aliasname)
#define weak_alias(name, aliasname)

/* The entry points of malloc.c get names of their own, so that
   hymalloc.c can export the glibc names, which some programs call.  */
#define __libc_malloc hymalloc_glibc_malloc
#define __libc_free hymalloc_glibc_free
#define __libc_calloc hymalloc_glibc_calloc
#define __libc_realloc hymalloc_glibc_realloc
#define __libc_memalign hymalloc_glibc_memalign
#define __libc_valloc hymalloc_glibc_valloc
#define __libc_pvalloc hymalloc_glibc_pvalloc
#define __posix_memalign hymalloc_glibc_posix_memalign
#define aligned_alloc hymalloc_glibc_aligned_alloc
#define free_sized hymalloc_glibc_free_sized
#define free_aligned_sized hymalloc_glibc_free_aligned_sized

/* System calls and functions that libc calls by internal names.  */
#define __mmap mmap
#define __munmap munmap
#define __mprotect mprotect
#define __madvise madvise
#define __mremap mremap
#define __sbrk sbrk
#define __get_nprocs get_nprocs
#define __clock_gettime clock_gettime
#define __libc_enable_secure hymalloc_secure
extern int hymalloc_secure attribute_hidden;

#define __getdents64 getdents64

/* As gnulib's verify.h.  */
#define verify(expr) _Static_assert (expr, "verify (" #expr ")")

/* malloc_stats locks stderr and keeps the stdio calls that print the
   statistics from being cancellation points, as libio does inside
   glibc; _flags2 is a public member of FILE.  */
#define _IO_flockfile flockfile
#define _IO_funlockfile funlockfile
#define _IO_FLAGS2_NOTCANCEL 2

/* Fatal errors.  */
extern void hymalloc_fatal (const char *message)
  __attribute__ ((noreturn)) attribute_hidden;
#define __libc_message(format, message) hymalloc_fatal (message)
#define __libc_fatal(message) hymalloc_fatal (message)
/* That of the C library can call malloc, and an arena is locked then.  */
#include <assert.h>
#define __assert_fail(assertion, file, line, function) \
  hymalloc_fatal ("assertion failed: " assertion)

/* The default size of transparent huge pages, as in the sysdeps
   directories of glibc.  */
#ifdef __aarch64__
# define MALLOC_DEFAULT_THP_PAGESIZE (1UL << 21)
#endif

#endif

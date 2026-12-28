/* Changed after glibc-2.44:
   2026-11-26 Hungyu Lin <dennylin0707@gmail.com>: malloc: Factor out page release from mtrim
   2026-11-26 Hungyu Lin <dennylin0707@gmail.com>: malloc: Let release_free_pages report a failed madvise
   2026-11-28 Hungyu Lin <dennylin0707@gmail.com>: malloc: Release idle free pages automatically
   2026-12-18 and 2026-12-22 Hungyu Lin <dennylin0707@gmail.com>: malloc: Combine adjacent release steps using measured page costs and time left
   2026-12-24 and 2026-12-25 Hungyu Lin <dennylin0707@gmail.com>: malloc: Keep large free chunks in order of their address and learn how much of them to keep, and take the memory for the blocks of small.c from them
   2026-12-26 and 2026-12-27 Hungyu Lin <dennylin0707@gmail.com>: malloc: Start large mapped blocks at different places, and just before the boundary of a huge page if the system uses them
   2026-12-27 Hungyu Lin <dennylin0707@gmail.com>: malloc: Keep track of padding when munmap fails
   2026-12-27 Hungyu Lin <dennylin0707@gmail.com>: malloc: Respect the huge page setting and the size of a mapping after realloc
   See SOURCE in the top directory of these files.  */

/* Malloc implementation for multiple threads without lock contention.
   Copyright (C) 1996-2026 Free Software Foundation, Inc.
   Copyright The GNU Toolchain Authors.
   This file is part of the GNU C Library.

   The GNU C Library is free software; you can redistribute it and/or
   modify it under the terms of the GNU Lesser General Public License as
   published by the Free Software Foundation; either version 2.1 of the
   License, or (at your option) any later version.

   The GNU C Library is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
   Lesser General Public License for more details.

   You should have received a copy of the GNU Lesser General Public
   License along with the GNU C Library; see the file COPYING.LIB.  If
   not, see <https://www.gnu.org/licenses/>.  */

/*
  This is a version (aka ptmalloc2) of malloc/free/realloc written by
  Doug Lea and adapted to multiple threads/arenas by Wolfram Gloger.

  There have been substantial changes made after the integration into
  glibc in all parts of the code.  Do not look for much commonality
  with the ptmalloc2 version.

* Version ptmalloc2-20011215
  based on:
  VERSION 2.7.0 Sun Mar 11 14:14:06 2001  Doug Lea  (dl at gee)

* Quickstart

  In order to compile this implementation, a Makefile is provided with
  the ptmalloc2 distribution, which has pre-defined targets for some
  popular systems (e.g. "make posix" for Posix threads).  All that is
  typically required with regard to compiler flags is the selection of
  the thread package via defining one out of USE_PTHREADS, USE_THR or
  USE_SPROC.  Check the thread-m.h file for what effects this has.
  Many/most systems will additionally require USE_TSD_DATA_HACK to be
  defined, so this is the default for "make posix".

* Why use this malloc?

  This is not the fastest, most space-conserving, most portable, or
  most tunable malloc ever written. However it is among the fastest
  while also being among the most space-conserving, portable and tunable.
  Consistent balance across these factors results in a good general-purpose
  allocator for malloc-intensive programs.

  The main properties of the algorithms are:
  * For large (>= 512 bytes) requests, it is a pure best-fit allocator,
    with ties normally decided via FIFO (i.e. least recently used).
  * For small (<= 64 bytes by default) requests, it is a caching
    allocator, that maintains pools of quickly recycled chunks.
  * In between, and for combinations of large and small requests, it does
    the best it can trying to meet both goals at once.
  * For very large requests (>= 128KB by default), it relies on system
    memory mapping facilities, if supported.

  For a longer but slightly out of date high-level description, see
     http://gee.cs.oswego.edu/dl/html/malloc.html

  You may already by default be using a C library containing a malloc
  that is  based on some version of this malloc (for example in
  linux). You might still want to use the one in this file in order to
  customize settings or to avoid overheads associated with library
  versions.

* Contents, described in more detail in "description of public routines" below.

  Standard (ANSI/SVID/...)  functions:
    malloc(size_t n);
    calloc(size_t n_elements, size_t element_size);
    free(void* p);
    realloc(void* p, size_t n);
    memalign(size_t alignment, size_t n);
    valloc(size_t n);
    mallinfo()
    mallopt(int parameter_number, int parameter_value)

  Additional functions:
    independent_calloc(size_t n_elements, size_t size, void* chunks[]);
    independent_comalloc(size_t n_elements, size_t sizes[], void* chunks[]);
    pvalloc(size_t n);
    malloc_trim(size_t pad);
    malloc_usable_size(void* p);
    malloc_stats();

* Vital statistics:

  Supported pointer representation:       4 or 8 bytes
  Supported size_t  representation:       4 or 8 bytes
       Note that size_t is allowed to be 4 bytes even if pointers are 8.
       You can adjust this by defining INTERNAL_SIZE_T

  Alignment:                              2 * sizeof(size_t) (default)
       (i.e., 8 byte alignment with 4byte size_t). This suffices for
       nearly all current machines and C compilers. However, you can
       define MALLOC_ALIGNMENT to be wider than this if necessary.

  Minimum overhead per allocated chunk:   4 or 8 bytes
       Each malloced chunk has a hidden word of overhead holding size
       and status information.

  Minimum allocated size: 4-byte ptrs:  16 bytes    (including 4 overhead)
			  8-byte ptrs:  24/32 bytes (including, 4/8 overhead)

       When a chunk is freed, 12 (for 4byte ptrs) or 20 (for 8 byte
       ptrs but 4 byte size) or 24 (for 8/8) additional bytes are
       needed; 4 (8) for a trailing size field and 8 (16) bytes for
       free list pointers. Thus, the minimum allocatable size is
       16/24/32 bytes.

       Even a request for zero bytes (i.e., malloc(0)) returns a
       pointer to something of the minimum allocatable size.

       The maximum overhead wastage (i.e., number of extra bytes
       allocated than were requested in malloc) is less than or equal
       to the minimum size, except for requests >= mmap_threshold that
       are serviced via mmap(), where the worst case wastage is 2 *
       sizeof(size_t) bytes plus the remainder from a system page (the
       minimal mmap unit); typically 4096 or 8192 bytes.

  Maximum allocated size:  4-byte size_t: 2^32 minus about two pages
			   8-byte size_t: 2^64 minus about two pages

       It is assumed that (possibly signed) size_t values suffice to
       represent chunk sizes. `Possibly signed' is due to the fact
       that `size_t' may be defined on a system as either a signed or
       an unsigned type. The ISO C standard says that it must be
       unsigned, but a few systems are known not to adhere to this.
       Additionally, even when size_t is unsigned, sbrk (which is by
       default used to obtain memory from system) accepts signed
       arguments, and may not be able to handle size_t-wide arguments
       with negative sign bit.  Generally, values that would
       appear as negative after accounting for overhead and alignment
       are supported only via mmap(), which does not have this
       limitation.

       Requests for sizes outside the allowed range will perform an optional
       failure action and then return null. (Requests may also
       also fail because a system is out of memory.)

  Thread-safety: thread-safe

  Compliance: I believe it is compliant with the 1997 Single Unix Specification
       Also SVID/XPG, ANSI C, and probably others as well.

* Synopsis of compile-time options:

    People have reported using previous versions of this malloc on all
    versions of Unix, sometimes by tweaking some of the defines
    below. It has been tested most extensively on Solaris and Linux.
    People also report using it in stand-alone embedded systems.

    The implementation is in straight, hand-tuned ANSI C.  It is not
    at all modular. (Sorry!)  It uses a lot of macros.  To be at all
    usable, this code should be compiled using an optimizing compiler
    (for example gcc -O3) that can simplify expressions and control
    paths. (FAQ: some macros import variables as arguments rather than
    declare locals because people reported that some debuggers
    otherwise get confused.)

    OPTION                     DEFAULT VALUE

    Compilation Environment options:

    HAVE_MREMAP                0

    Changing default word sizes:

    INTERNAL_SIZE_T            size_t

    Configuration and functionality options:

    USE_PUBLIC_MALLOC_WRAPPERS NOT defined
    USE_MALLOC_LOCK            NOT defined
    MALLOC_DEBUG               NOT defined
    REALLOC_ZERO_BYTES_FREES   1

    Options for customizing MORECORE:

    MORECORE                   sbrk
    MORECORE_FAILURE           -1
    MORECORE_CONTIGUOUS        1
    MORECORE_CANNOT_TRIM       NOT defined
    MORECORE_CLEARS            1
    MMAP_AS_MORECORE_SIZE      (1024 * 1024)

    Tuning options that are also dynamically changeable via mallopt:

    DEFAULT_TRIM_THRESHOLD     128 * 1024
    DEFAULT_TOP_PAD            0
    DEFAULT_MMAP_THRESHOLD     128 * 1024
    DEFAULT_MMAP_MAX           65536

    There are several other #defined constants and macros that you
    probably don't want to touch unless you are extending or adapting malloc.  */

#include <stddef.h>   /* for size_t */
#include <stdlib.h>   /* for getenv(), abort() */
#include <unistd.h>   /* for __libc_enable_secure */

#include <atomic.h>
#include <_itoa.h>
#include <bits/wordsize.h>
#include <sys/sysinfo.h>

#include <ldsodefs.h>
#include <setvmaname.h>

#include <unistd.h>
#include <stdio.h>    /* needed for malloc_stats */
#include <errno.h>
#include <assert.h>
#include <intprops.h>

#include <shlib-compat.h>

/* For uintptr_t.  */
#include <stdint.h>

/* For stdc_count_ones.  */
#include <stdbit.h>

/* For va_arg, va_start, va_end.  */
#include <stdarg.h>

/* For MIN, MAX, powerof2.  */
#include <sys/param.h>

/* For ALIGN_UP et. al.  */
#include <libc-pointer-arith.h>

/* For internal malloc interfaces and declarations.  */
#include <malloc/malloc-internal.h>

/* For SINGLE_THREAD_P.  */
#include <sysdep-cancel.h>

#include <libc-internal.h>

/* For tcache double-free check.  */
#include <random-bits.h>
#include <sys/random.h>
#include <not-cancel.h>

/* For __clock_gettime, used to release idle free pages.  */
#include <time.h>

verify (sizeof (unsigned long) == sizeof (size_t));
verify (sizeof (void *) == sizeof (size_t));
verify (sizeof (void *) == 4 || sizeof (void *) == 8);
verify (PTRDIFF_MAX <= SIZE_MAX / 2);

/*
  Debugging:

  Because freed chunks may be overwritten with bookkeeping fields, this
  malloc will often die when freed memory is overwritten by user
  programs.  This can be very effective (albeit in an annoying way)
  in helping track down dangling pointers.

  If you compile with -DMALLOC_DEBUG, a number of assertion checks are
  enabled that will catch more memory errors. You probably won't be
  able to make much sense of the actual assertion errors, but they
  should help you locate incorrectly overwritten memory.  The checking
  is fairly extensive, and will slow down execution
  noticeably. Calling malloc_stats or mallinfo with MALLOC_DEBUG set
  will attempt to check every non-mmapped allocated and free chunk in
  the course of computing the summaries. (By nature, mmapped regions
  cannot be checked very much automatically.)

  Setting MALLOC_DEBUG may also be helpful if you are trying to modify
  this code. The assertions in the check routines spell out in more
  detail the assumptions and invariants underlying the algorithms.

  Setting MALLOC_DEBUG does NOT provide an automated mechanism for
  checking that all accesses to malloced memory stay within their
  bounds. However, there are several add-ons and adaptations of this
  or other mallocs available that do this.
*/

#ifndef MALLOC_DEBUG
#define MALLOC_DEBUG 0
#endif

#if USE_TCACHE
/* We want 64 entries.  This is an arbitrary limit, which tunables can reduce.  */
# define TCACHE_SMALL_BINS		64
# define TCACHE_LARGE_BINS		12 /* Up to 4M chunks */
# define TCACHE_MAX_BINS	(TCACHE_SMALL_BINS + TCACHE_LARGE_BINS)
# define MAX_TCACHE_SMALL_SIZE	tidx2csize (TCACHE_SMALL_BINS-1)

# define tidx2csize(idx)	(((size_t) idx) * MALLOC_ALIGNMENT + MINSIZE)
# define tidx2usize(idx)	(((size_t) idx) * MALLOC_ALIGNMENT + MINSIZE - SIZE_SZ)

/* When "x" is from chunksize().  */
# define csize2tidx(x) (((x) - MINSIZE) / MALLOC_ALIGNMENT)
/* When "x" is a user-provided size.  */
# define usize2tidx(x) csize2tidx (checked_request2size (x))

/* With rounding and alignment, the bins are...
   idx 0   bytes 0..24 (64-bit) or 0..12 (32-bit)
   idx 1   bytes 25..40 or 13..20
   idx 2   bytes 41..56 or 21..28
   etc.  */

/* This is another arbitrary limit, which tunables can change.  Each
   tcache bin will hold at most this number of chunks.  */
# define TCACHE_FILL_COUNT 16

/* Maximum chunks in tcache bins for tunables.  This value must fit the range
   of tcache->num_slots[] entries, else they may overflow.  */
# define MAX_TCACHE_COUNT UINT16_MAX
#endif

/* Safe-Linking:
   Use randomness from ASLR (mmap_base) to protect single-linked lists
   of TCache.  That is, mask the "next" pointers of the
   lists' chunks, and also perform allocation alignment checks on them.
   This mechanism reduces the risk of pointer hijacking, as was done with
   Safe-Unlinking in the double-linked lists of Small-Bins.
   It assumes a minimum page size of 4096 bytes (12 bits).  Systems with
   larger pages provide less entropy, although the pointer mangling
   still works.  */
#define PROTECT_PTR(pos, ptr) \
  ((__typeof (ptr)) ((((size_t) pos) >> 12) ^ ((size_t) ptr)))
#define REVEAL_PTR(ptr)  PROTECT_PTR (&ptr, ptr)

/*
  The REALLOC_ZERO_BYTES_FREES macro controls the behavior of realloc (p, 0)
  when p is nonnull.  If the macro is nonzero, the realloc call returns NULL;
  otherwise, the call returns what malloc (0) would.  In either case,
  p is freed.  Glibc uses a nonzero REALLOC_ZERO_BYTES_FREES, which
  implements common historical practice.

  ISO C17 says the realloc call has implementation-defined behavior,
  and it might not even free p.
*/

#ifndef REALLOC_ZERO_BYTES_FREES
#define REALLOC_ZERO_BYTES_FREES 1
#endif

/* Definition for getting more memory from the OS.  */
#include "morecore.c"

#define MORECORE         (*__glibc_morecore)
#define MORECORE_FAILURE  NULL

static int extra_mmap_prot = 0;


/*
  MORECORE-related declarations. By default, rely on sbrk
*/


/*
  MORECORE is the name of the routine to call to obtain more memory
  from the system.  See below for general guidance on writing
  alternative MORECORE functions, as well as a version for WIN32 and a
  sample version for pre-OSX macos.
*/

#ifndef MORECORE
#define MORECORE sbrk
#endif

/*
  MORECORE_FAILURE is the value returned upon failure of MORECORE
  as well as mmap. Since it cannot be an otherwise valid memory address,
  and must reflect values of standard sys calls, you probably ought not
  try to redefine it.
*/

#ifndef MORECORE_FAILURE
#define MORECORE_FAILURE (-1)
#endif

/*
  If MORECORE_CONTIGUOUS is true, take advantage of fact that
  consecutive calls to MORECORE with positive arguments always return
  contiguous increasing addresses.  This is true of unix sbrk.  Even
  if not defined, when regions happen to be contiguous, malloc will
  permit allocations spanning regions obtained from different
  calls. But defining this when applicable enables some stronger
  consistency checks and space efficiencies.
*/

#ifndef MORECORE_CONTIGUOUS
#define MORECORE_CONTIGUOUS 1
#endif

/*
  Define MORECORE_CANNOT_TRIM if your version of MORECORE
  cannot release space back to the system when given negative
  arguments. This is generally necessary only if you are using
  a hand-crafted MORECORE function that cannot handle negative arguments.
*/

/* #define MORECORE_CANNOT_TRIM */

/*  MORECORE_CLEARS           (default 1)
     The degree to which the routine mapped to MORECORE zeroes out
     memory: never (0), only for newly allocated space (1) or always
     (2).  The distinction between (1) and (2) is necessary because on
     some systems, if the application first decrements and then
     increments the break value, the contents of the reallocated space
     are unspecified.
 */

#ifndef MORECORE_CLEARS
# define MORECORE_CLEARS 1
#endif


/*
   MMAP_AS_MORECORE_SIZE is the minimum mmap size argument to use if
   sbrk fails, and mmap is used as a backup.  The value must be a
   multiple of page size.  This backup strategy generally applies only
   when systems have "holes" in address space, so sbrk cannot perform
   contiguous expansion, but there is still space available on system.
   On systems for which this is known to be useful (i.e. most linux
   kernels), this occurs only when programs allocate huge amounts of
   memory.  Between this, and the fact that mmap regions tend to be
   limited, the size should be large, to avoid too many mmap calls and
   thus avoid running out of kernel resources.  */

#ifndef MMAP_AS_MORECORE_SIZE
#define MMAP_AS_MORECORE_SIZE (1024 * 1024)
#endif

/*
  Define HAVE_MREMAP to make realloc() use mremap() to re-allocate
  large blocks.
*/

#ifndef HAVE_MREMAP
#define HAVE_MREMAP 0
#endif

/*
  This version of malloc supports the standard SVID/XPG mallinfo
  routine that returns a struct containing usage properties and
  statistics. It should work on any SVID/XPG compliant system that has
  a /usr/include/malloc.h defining struct mallinfo. (If you'd like to
  install such a thing yourself, cut out the preliminary declarations
  as described above and below and save them in a malloc.h file. But
  there's no compelling reason to bother to do this.)

  The main declaration needed is the mallinfo struct that is returned
  (by-copy) by mallinfo().  The SVID/XPG mallinfo struct contains a
  bunch of fields that are not even meaningful in this version of
  malloc.  These fields are are instead filled by mallinfo() with
  other numbers that might be of interest.
*/


/* ---------- description of public routines ------------ */

#if IS_IN (libc)
/*
  malloc(size_t n)
  Returns a pointer to a newly allocated chunk of at least n bytes, or null
  if no space is available. Additionally, on failure, errno is
  set to ENOMEM on ANSI C systems.

  If n is zero, malloc returns a minimum-sized chunk. (The minimum
  size is 16 bytes on most 32bit systems, and 24 or 32 bytes on 64bit
  systems.)  On most systems, size_t is an unsigned type, so calls
  with negative arguments are interpreted as requests for huge amounts
  of space, which will often fail. The maximum supported value of n
  differs across systems, but is in all cases less than the maximum
  representable value of a size_t.
*/
void *__libc_malloc (size_t);
libc_hidden_proto (__libc_malloc)

static void *__libc_calloc2 (size_t);
static void *__libc_malloc2 (size_t);

/*
  free(void* p)
  Releases the chunk of memory pointed to by p, that had been previously
  allocated using malloc or a related routine such as realloc.
  It has no effect if p is null. It can have arbitrary (i.e., bad!)
  effects if p has already been freed.

  Unless disabled (using mallopt), freeing very large spaces will
  when possible, automatically trigger operations that give
  back unused memory to the system, thus reducing program footprint.
*/
void     __libc_free(void*);
libc_hidden_proto (__libc_free)

/*
  calloc(size_t n_elements, size_t element_size);
  Returns a pointer to n_elements * element_size bytes, with all locations
  set to zero.
*/
void*  __libc_calloc(size_t, size_t);

/*
  realloc(void* p, size_t n)
  Returns a pointer to a chunk of size n that contains the same data
  as does chunk p up to the minimum of (n, p's size) bytes, or null
  if no space is available.

  The returned pointer may or may not be the same as p. The algorithm
  prefers extending p when possible, otherwise it employs the
  equivalent of a malloc-copy-free sequence.

  If p is null, realloc is equivalent to malloc.

  If space is not available, realloc returns null, errno is set (if on
  ANSI) and p is NOT freed.

  if n is for fewer bytes than already held by p, the newly unused
  space is lopped off and freed if possible.  Unless the #define
  REALLOC_ZERO_BYTES_FREES is set, realloc with a size argument of
  zero (re)allocates a minimum-sized chunk.

  Large chunks that were internally obtained via mmap will always be
  grown using malloc-copy-free sequences unless the system supports
  MREMAP (currently only linux).

  The old unix realloc convention of allowing the last-free'd chunk
  to be used as an argument to realloc is not supported.
*/
void*  __libc_realloc(void*, size_t);
libc_hidden_proto (__libc_realloc)

/*
  memalign(size_t alignment, size_t n);
  Returns a pointer to a newly allocated chunk of n bytes, aligned
  in accord with the alignment argument.

  The alignment argument should be a power of two. If the argument is
  not a power of two, the nearest greater power is used.
  8-byte alignment is guaranteed by normal malloc calls, so don't
  bother calling memalign with an argument of 8 or less.

  Overreliance on memalign is a sure way to fragment space.
*/
void*  __libc_memalign(size_t, size_t);
libc_hidden_proto (__libc_memalign)

/*
  valloc(size_t n);
  Equivalent to memalign(pagesize, n), where pagesize is the page
  size of the system. If the pagesize is unknown, 4096 is used.
*/
void*  __libc_valloc(size_t);



/*
  mallinfo()
  Returns (by copy) a struct containing various summary statistics:

  arena:     current total non-mmapped bytes allocated from system
  ordblks:   the number of free chunks
  hblks:     current number of mmapped regions
  hblkhd:    total bytes held in mmapped regions
  usmblks:   always 0
  uordblks:  current total allocated space (normal or mmapped)
  fordblks:  total free space
  keepcost:  the maximum number of bytes that could ideally be released
	       back to system via malloc_trim. ("ideally" means that
	       it ignores page restrictions etc.)

  Because these fields are ints, but internal bookkeeping may
  be kept as longs, the reported values may wrap around zero and
  thus be inaccurate.
*/
struct mallinfo2 __libc_mallinfo2(void);
libc_hidden_proto (__libc_mallinfo2)

struct mallinfo __libc_mallinfo(void);


/*
  pvalloc(size_t n);
  Equivalent to valloc(minimum-page-that-holds(n)), that is,
  round up n to nearest pagesize.
 */
void*  __libc_pvalloc(size_t);

/*
  malloc_trim(size_t pad);

  If possible, gives memory back to the system (via negative
  arguments to sbrk) if there is unused memory at the `high' end of
  the malloc pool. You can call this after freeing large blocks of
  memory to potentially reduce the system-level memory requirements
  of a program. However, it cannot guarantee to reduce memory. Under
  some allocation patterns, some large free blocks of memory will be
  locked between two used chunks, so they cannot be given back to
  the system.

  The `pad' argument to malloc_trim represents the amount of free
  trailing space to leave untrimmed. If this argument is zero,
  only the minimum amount of memory to maintain internal data
  structures will be left (one page or less). Non-zero arguments
  can be supplied to maintain enough trailing space to service
  future expected allocations without having to re-obtain memory
  from the system.

  Malloc_trim returns 1 if it actually released any memory, else 0.
  On systems that do not support "negative sbrks", it will always
  return 0.
*/
int      __malloc_trim(size_t);

/*
  malloc_usable_size(void* p);

  Returns the number of bytes you can actually use in
  an allocated chunk, which may be more than you requested (although
  often not) due to alignment and minimum size constraints.
  You can use this many bytes without worrying about
  overwriting other allocated objects. This is not a particularly great
  programming practice. malloc_usable_size can be more useful in
  debugging and assertions, for example:

  p = malloc(n);
  assert(malloc_usable_size(p) >= 256);

*/
size_t   __malloc_usable_size(void*);

/*
  malloc_stats();
  Prints on stderr the amount of space obtained from the system (both
  via sbrk and mmap), the maximum amount (which may be more than
  current if malloc_trim and/or munmap got called), and the current
  number of bytes allocated via malloc (or realloc, etc) but not yet
  freed. Note that this is the number of bytes allocated, not the
  number requested. It will be larger than the number requested
  because of alignment and bookkeeping overhead. Because it includes
  alignment wastage as being in use, this figure may be greater than
  zero even when no user-level chunks are allocated.

  The reported current and maximum system memory can be inaccurate if
  a program makes other calls to system memory allocation functions
  (normally sbrk) outside of malloc.

  malloc_stats prints only the most commonly interesting statistics.
  More information can be obtained by calling mallinfo.

*/
void     __malloc_stats(void);

/*
  posix_memalign(void **memptr, size_t alignment, size_t size);

  POSIX wrapper like memalign(), checking for validity of size.
*/
int      __posix_memalign(void **, size_t, size_t);
#endif /* IS_IN (libc) */

/*
  mallopt(int parameter_number, int parameter_value)
  Sets tunable parameters The format is to provide a
  (parameter-number, parameter-value) pair.  mallopt then sets the
  corresponding parameter to the argument value if it can (i.e., so
  long as the value is meaningful), and returns 1 if successful else
  0.  SVID/XPG/ANSI defines four standard param numbers for mallopt,
  normally defined in malloc.h. These params (M_MXFAST, M_NLBLKS, M_GRAIN,
  M_KEEP) don't apply to our malloc, so setting them has no effect. But this
  malloc also supports four other options in mallopt. See below for details.
  Briefly, supported parameters are as follows (listed defaults are for
  "typical" configurations).

  Symbol            param #   default    allowed param values
  M_MXFAST          1         64         0-80  (deprecated)
  M_TRIM_THRESHOLD -1         128*1024   any   (-1U disables trimming)
  M_TOP_PAD        -2         0          any
  M_MMAP_THRESHOLD -3         128*1024   any   (or 0 if no MMAP support)
  M_MMAP_MAX       -4         65536      any   (0 disables use of mmap)
*/
int      __libc_mallopt(int, int);
#if IS_IN (libc)
libc_hidden_proto (__libc_mallopt)
#endif

/* mallopt tuning options */


/*
  M_TRIM_THRESHOLD is the maximum amount of unused top-most memory
  to keep before releasing via malloc_trim in free().

  Automatic trimming is mainly useful in long-lived programs.
  Because trimming via sbrk can be slow on some systems, and can
  sometimes be wasteful (in cases where programs immediately
  afterward allocate more large chunks) the value should be high
  enough so that your overall system performance would improve by
  releasing this much memory.

  The trim threshold and the mmap control parameters (see below)
  can be traded off with one another. Trimming and mmapping are
  two different ways of releasing unused memory back to the
  system. Between these two, it is often possible to keep
  system-level demands of a long-lived program down to a bare
  minimum. For example, in one test suite of sessions measuring
  the XF86 X server on Linux, using a trim threshold of 128K and a
  mmap threshold of 192K led to near-minimal long term resource
  consumption.

  If you are using this malloc in a long-lived program, it should
  pay to experiment with these values.  As a rough guide, you
  might set to a value close to the average size of a process
  (program) running on your system.  Releasing this much memory
  would allow such a process to run in memory.  Generally, it's
  worth it to tune for trimming rather than memory mapping when a
  program undergoes phases where several large chunks are
  allocated and released in ways that can reuse each other's
  storage, perhaps mixed with phases where there are no such
  chunks at all.  And in well-behaved long-lived programs,
  controlling release of large blocks via trimming versus mapping
  is usually faster.

  However, in most programs, these parameters serve mainly as
  protection against the system-level effects of carrying around
  massive amounts of unneeded memory. Since frequent calls to
  sbrk, mmap, and munmap otherwise degrade performance, the default
  parameters are set to relatively high values that serve only as
  safeguards.

  The trim value It must be greater than page size to have any useful
  effect.  To disable trimming completely, you can set to
  (unsigned long)(-1)

  You can force an attempted trim by calling malloc_trim.

  Also, trimming is not generally possible in cases where
  the main arena is obtained via mmap.

  Note that the trick some people use of mallocing a huge space and
  then freeing it at program startup, in an attempt to reserve system
  memory, doesn't have the intended effect under automatic trimming,
  since that memory will immediately be returned to the system.
*/

#define M_TRIM_THRESHOLD       -1

#ifndef DEFAULT_TRIM_THRESHOLD
#define DEFAULT_TRIM_THRESHOLD (128 * 1024)
#endif

/*
  M_TOP_PAD is the amount of extra `padding' space to allocate or
  retain whenever sbrk is called. It is used in two ways internally:

  * When sbrk is called to extend the top of the arena to satisfy
  a new malloc request, this much padding is added to the sbrk
  request.

  * When malloc_trim is called automatically from free(),
  it is used as the `pad' argument.

  In both cases, the actual amount of padding is rounded
  so that the end of the arena is always a system page boundary.

  The main reason for using padding is to avoid calling sbrk so
  often. Having even a small pad greatly reduces the likelihood
  that nearly every malloc request during program start-up (or
  after trimming) will invoke sbrk, which needlessly wastes
  time.

  Automatic rounding-up to page-size units is normally sufficient
  to avoid measurable overhead, so the default is 0.  However, in
  systems where sbrk is relatively slow, it can pay to increase
  this value, at the expense of carrying around more memory than
  the program needs.
*/

#define M_TOP_PAD              -2

#ifndef DEFAULT_TOP_PAD
#define DEFAULT_TOP_PAD        (0)
#endif

/*
  MMAP_THRESHOLD_MAX and _MIN are the bounds on the dynamically
  adjusted MMAP_THRESHOLD.
*/

#ifndef DEFAULT_MMAP_THRESHOLD_MIN
#define DEFAULT_MMAP_THRESHOLD_MIN (128 * 1024)
#endif

#ifndef DEFAULT_MMAP_THRESHOLD_MAX
  /* For 32-bit platforms we cannot increase the maximum mmap
     threshold much because it is also the minimum value for the
     maximum heap size and its alignment.  Going above 512k (i.e., 1M
     for new heaps) wastes too much address space.  */
# if __WORDSIZE == 32
#  define DEFAULT_MMAP_THRESHOLD_MAX (512 * 1024)
# else
#  define DEFAULT_MMAP_THRESHOLD_MAX (4 * 1024 * 1024 * sizeof(long))
# endif
#endif

/*
  M_MMAP_THRESHOLD is the request size threshold for using mmap()
  to service a request. Requests of at least this size that cannot
  be allocated using already-existing space will be serviced via mmap.
  (If enough normal freed space already exists it is used instead.)

  Using mmap segregates relatively large chunks of memory so that
  they can be individually obtained and released from the host
  system. A request serviced through mmap is never reused by any
  other request (at least not directly; the system may just so
  happen to remap successive requests to the same locations).

  Segregating space in this way has the benefits that:

   1. Mmapped space can ALWAYS be individually released back
      to the system, which helps keep the system level memory
      demands of a long-lived program low.
   2. Mapped memory can never become `locked' between
      other chunks, as can happen with normally allocated chunks, which
      means that even trimming via malloc_trim would not release them.
   3. On some systems with "holes" in address spaces, mmap can obtain
      memory that sbrk cannot.

  However, it has the disadvantages that:

   1. The space cannot be reclaimed, consolidated, and then
      used to service later requests, as happens with normal chunks.
   2. It can lead to more wastage because of mmap page alignment
      requirements
   3. It causes malloc performance to be more dependent on host
      system memory management support routines which may vary in
      implementation quality and may impose arbitrary
      limitations. Generally, servicing a request via normal
      malloc steps is faster than going through a system's mmap.

  The advantages of mmap nearly always outweigh disadvantages for
  "large" chunks, but the value of "large" varies across systems.  The
  default is an empirically derived value that works well in most
  systems.


  Update in 2006:
  The above was written in 2001. Since then the world has changed a lot.
  Memory got bigger. Applications got bigger. The virtual address space
  layout in 32 bit linux changed.

  In the new situation, brk() and mmap space is shared and there are no
  artificial limits on brk size imposed by the kernel. What is more,
  applications have started using transient allocations larger than the
  128Kb as was imagined in 2001.

  The price for mmap is also high now; each time glibc mmaps from the
  kernel, the kernel is forced to zero out the memory it gives to the
  application. Zeroing memory is expensive and eats a lot of cache and
  memory bandwidth. This has nothing to do with the efficiency of the
  virtual memory system, by doing mmap the kernel just has no choice but
  to zero.

  In 2001, the kernel had a maximum size for brk() which was about 800
  megabytes on 32 bit x86, at that point brk() would hit the first
  mmaped shared libraries and couldn't expand anymore. With current 2.6
  kernels, the VA space layout is different and brk() and mmap
  both can span the entire heap at will.

  Rather than using a static threshold for the brk/mmap tradeoff,
  we are now using a simple dynamic one. The goal is still to avoid
  fragmentation. The old goals we kept are
  1) try to get the long lived large allocations to use mmap()
  2) really large allocations should always use mmap()
  and we're adding now:
  3) transient allocations should use brk() to avoid forcing the kernel
     having to zero memory over and over again

  The implementation works with a sliding threshold, which is by default
  limited to go between 128Kb and 32Mb (64Mb for 64 bit machines) and starts
  out at 128Kb as per the 2001 default.

  This allows us to satisfy requirement 1) under the assumption that long
  lived allocations are made early in the process' lifespan, before it has
  started doing dynamic allocations of the same size (which will
  increase the threshold).

  The upperbound on the threshold satisfies requirement 2)

  The threshold goes up in value when the application frees memory that was
  allocated with the mmap allocator. The idea is that once the application
  starts freeing memory of a certain size, it's highly probable that this is
  a size the application uses for transient allocations. This estimator
  is there to satisfy the new third requirement.

*/

#define M_MMAP_THRESHOLD      -3

#ifndef DEFAULT_MMAP_THRESHOLD
#define DEFAULT_MMAP_THRESHOLD DEFAULT_MMAP_THRESHOLD_MIN
#endif

/*
  M_MMAP_MAX is the maximum number of requests to simultaneously
  service using mmap. This parameter exists because
  some systems have a limited number of internal tables for
  use by mmap, and using more than a few of them may degrade
  performance.

  The default is set to a value that serves only as a safeguard.
  Setting to 0 disables use of mmap for servicing large requests.
*/

#define M_MMAP_MAX             -4

#ifndef DEFAULT_MMAP_MAX
#define DEFAULT_MMAP_MAX       (65536)
#endif

#include <malloc.h>

#ifndef RETURN_ADDRESS
#define RETURN_ADDRESS(X_) (NULL)
#endif

/* Forward declarations.  */
struct malloc_chunk;
typedef struct malloc_chunk* mchunkptr;

/* Internal routines.  */

static void*  _int_malloc(mstate, size_t);
static void _int_free_chunk (mstate, mchunkptr, INTERNAL_SIZE_T);
static void _int_free_merge_chunk (mstate, mchunkptr, INTERNAL_SIZE_T);
static INTERNAL_SIZE_T _int_free_create_chunk (mstate,
					       mchunkptr, INTERNAL_SIZE_T,
					       mchunkptr, INTERNAL_SIZE_T,
					       INTERNAL_SIZE_T);
static void _int_free_maybe_trim (mstate, INTERNAL_SIZE_T);
static void trim_note_freed (mstate, mchunkptr, INTERNAL_SIZE_T,
			     INTERNAL_SIZE_T, INTERNAL_SIZE_T);
static void trim_after_free (mstate);
static int release_free_pages (mstate, mchunkptr, INTERNAL_SIZE_T, size_t,
			       size_t);
static void*  _int_realloc(mstate, mchunkptr, INTERNAL_SIZE_T,
			   INTERNAL_SIZE_T);
static void*  _int_memalign(mstate, size_t, size_t);
#if IS_IN (libc)
static void*  _mid_memalign(size_t, size_t);
#endif

#if USE_TCACHE
static void malloc_printerr_tail(const char *str);
#endif
static void malloc_printerr(const char *str) __attribute__ ((noreturn));

static void munmap_chunk(mchunkptr p);
#if HAVE_MREMAP
static mchunkptr mremap_chunk(mchunkptr p, size_t new_size);
#endif

static size_t musable (void *mem);

/* ------------------ MMAP support ------------------  */


#include <fcntl.h>
#include <sys/mman.h>

#if !defined(MAP_ANONYMOUS) && defined(MAP_ANON)
# define MAP_ANONYMOUS MAP_ANON
#endif

#define MMAP(addr, size, prot, flags) \
 __mmap((addr), (size), (prot), (flags)|MAP_ANONYMOUS|MAP_PRIVATE, -1, 0)


/*
  -----------------------  Chunk representations -----------------------
*/


/*
  This struct declaration is misleading (but accurate and necessary).
  It declares a "view" into memory allowing access to necessary
  fields at known offsets from a given base. See explanation below.
*/

struct malloc_chunk {

  INTERNAL_SIZE_T      mchunk_prev_size;  /* Size of previous chunk (if free).  */
  INTERNAL_SIZE_T      mchunk_size;       /* Size in bytes, including overhead. */

  struct malloc_chunk* fd;         /* double links -- used only if free. */
  struct malloc_chunk* bk;

  /* Only used for large blocks: pointer to next larger size.  */
  struct malloc_chunk* fd_nextsize; /* double links -- used only if free. */
  struct malloc_chunk* bk_nextsize;
};


/*
   malloc_chunk details:

    (The following includes lightly edited explanations by Colin Plumb.)

    Chunks of memory are maintained using a `boundary tag' method as
    described in e.g., Knuth or Standish.  (See the paper by Paul
    Wilson ftp://ftp.cs.utexas.edu/pub/garbage/allocsrv.ps for a
    survey of such techniques.)  Sizes of free chunks are stored both
    in the front of each chunk and at the end.  This makes
    consolidating fragmented chunks into bigger chunks very fast.  The
    size fields also hold bits representing whether chunks are free or
    in use.

    An allocated chunk looks like this:


    chunk-> +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
	    |             Size of previous chunk, if unallocated (P clear)  |
	    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
	    |             Size of chunk, in bytes                     |A|M|P|
      mem-> +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
	    |             User data starts here...                          .
	    .                                                               .
	    .             (malloc_usable_size() bytes)                      .
	    .                                                               |
nextchunk-> +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
	    |             (size of chunk, but used for application data)    |
	    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
	    |             Size of next chunk, in bytes                |A|0|1|
	    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+

    Where "chunk" is the front of the chunk for the purpose of most of
    the malloc code, but "mem" is the pointer that is returned to the
    user.  "Nextchunk" is the beginning of the next contiguous chunk.

    Chunks always begin on even word boundaries, so the mem portion
    (which is returned to the user) is also on an even word boundary, and
    thus at least double-word aligned.

    Free chunks are stored in circular doubly-linked lists, and look like this:

    chunk-> +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
	    |             Size of previous chunk, if unallocated (P clear)  |
	    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
    `head:' |             Size of chunk, in bytes                     |A|0|P|
      mem-> +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
	    |             Forward pointer to next chunk in list             |
	    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
	    |             Back pointer to previous chunk in list            |
	    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
	    |             Unused space (may be 0 bytes long)                .
	    .                                                               .
	    .                                                               |
nextchunk-> +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
    `foot:' |             Size of chunk, in bytes                           |
	    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+
	    |             Size of next chunk, in bytes                |A|0|0|
	    +-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+-+

    The P (PREV_INUSE) bit, stored in the unused low-order bit of the
    chunk size (which is always a multiple of two words), is an in-use
    bit for the *previous* chunk.  If that bit is *clear*, then the
    word before the current chunk size contains the previous chunk
    size, and can be used to find the front of the previous chunk.
    The very first chunk allocated always has this bit set,
    preventing access to non-existent (or non-owned) memory. If
    prev_inuse is set for any given chunk, then you CANNOT determine
    the size of the previous chunk, and might even get a memory
    addressing fault when trying to do so.

    The A (NON_MAIN_ARENA) bit is cleared for chunks on the initial,
    main arena, described by the main_arena variable.  When additional
    threads are spawned, each thread receives its own arena (up to a
    configurable limit, after which arenas are reused for multiple
    threads), and the chunks in these arenas have the A bit set.  To
    find the arena for a chunk on such a non-main arena, heap_for_ptr
    performs a bit mask operation and indirection through the ar_ptr
    member of the per-heap header heap_info (see arena.c).

    Note that the `foot' of the current chunk is actually represented
    as the prev_size of the NEXT chunk. This makes it easier to
    deal with alignments etc but can be very confusing when trying
    to extend or adapt this code.

    The two exceptions to all this are:

     1. The special chunk `top' doesn't bother using the
	trailing size field since there is no next contiguous chunk
	that would have to index off it. After initialization, `top'
	is forced to always exist.  If it would become less than
	MINSIZE bytes long, it is replenished.

     2. Chunks allocated via mmap, which have the second-lowest-order
	bit M (IS_MMAPPED) set in their size fields.  Because they are
	allocated one-by-one, each must contain its own trailing size
	field.  If the M bit is set, the other bits are ignored
	(because mmapped chunks are neither in an arena, nor adjacent
	to a freed chunk).  The M bit is also used for chunks which
	originally came from a dumped heap via malloc_set_state in
	hooks.c.
*/

/*
  ---------- Size and alignment checks and conversions ----------
*/

/* The chunk header is two SIZE_SZ elements, but this is used widely, so
   we define it here for clarity later.  */
#define CHUNK_HDR_SZ (2 * SIZE_SZ)

/* Convert a chunk address to a user mem pointer.  */
#define chunk2mem(p) ((void*)((char*)(p) + CHUNK_HDR_SZ))

/* Convert a user mem pointer to a chunk address.  */
#define mem2chunk(mem) ((mchunkptr) (((char*)(mem) - CHUNK_HDR_SZ)))

/* The smallest possible chunk */
#define MIN_CHUNK_SIZE        (offsetof(struct malloc_chunk, fd_nextsize))

/* The smallest size we can malloc is an aligned minimal chunk */

#define MINSIZE  \
  (unsigned long)(((MIN_CHUNK_SIZE+MALLOC_ALIGN_MASK) & ~MALLOC_ALIGN_MASK))

/* Check if m has acceptable alignment */

#define misaligned_mem(m)  ((uintptr_t)(m) & MALLOC_ALIGN_MASK)

#define misaligned_chunk(p) (misaligned_mem( chunk2mem (p)))

/* Check if REQ overflows when padded and aligned and if the resulting
   value is less than PTRDIFF_T.  Returns the requested size or
   MINSIZE in case the value is less than MINSIZE, or SIZE_MAX if any
   of the previous checks fail.  */
static __always_inline size_t
checked_request2size (size_t req)
{
  if (__glibc_unlikely (req > PTRDIFF_MAX))
    return SIZE_MAX;

  return (req + SIZE_SZ + MALLOC_ALIGN_MASK < MINSIZE
	  ? MINSIZE
	  : (req + SIZE_SZ + MALLOC_ALIGN_MASK) & ~MALLOC_ALIGN_MASK);
}

/*
   --------------- Physical chunk operations ---------------
 */


/* size field is or'ed with PREV_INUSE when previous adjacent chunk in use */
#define PREV_INUSE 0x1

/* extract inuse bit of previous chunk */
#define prev_inuse(p)       ((p)->mchunk_size & PREV_INUSE)


/* size field is or'ed with IS_MMAPPED if the chunk was obtained with mmap() */
#define IS_MMAPPED 0x2

/* check for mmap()'ed chunk */
#define chunk_is_mmapped(p) ((p)->mchunk_size & IS_MMAPPED)


/* size field is or'ed with NON_MAIN_ARENA if the chunk was obtained
   from a non-main arena.  This is only set immediately before handing
   the chunk to the user, if necessary.  */
#define NON_MAIN_ARENA 0x4

/* Check for chunk from main arena.  */
#define chunk_main_arena(p) (((p)->mchunk_size & NON_MAIN_ARENA) == 0)

/* Mark a chunk as not being on the main arena.  */
#define set_non_main_arena(p) ((p)->mchunk_size |= NON_MAIN_ARENA)


/*
   Bits to mask off when extracting size

   Note: IS_MMAPPED is intentionally not masked off from size field in
   macros for which mmapped chunks should never be seen. This should
   cause helpful core dumps to occur if it is tried by accident by
   people extending or adapting this malloc.
 */
#define SIZE_BITS (PREV_INUSE | IS_MMAPPED | NON_MAIN_ARENA)

/* Get size, ignoring use bits */
#define chunksize(p) (chunksize_nomask (p) & ~(SIZE_BITS))

/* Like chunksize, but do not mask SIZE_BITS.  */
#define chunksize_nomask(p)         ((p)->mchunk_size)

/* Ptr to next physical malloc_chunk. */
#define next_chunk(p) ((mchunkptr) (((char *) (p)) + chunksize (p)))

/* Size of the chunk below P.  Only valid if !prev_inuse (P).  */
#define prev_size(p) ((p)->mchunk_prev_size)

/* Set the size of the chunk below P.  Only valid if !prev_inuse (P).  */
#define set_prev_size(p, sz) ((p)->mchunk_prev_size = (sz))

/* Ptr to previous physical malloc_chunk.  Only valid if !prev_inuse (P).  */
#define prev_chunk(p) ((mchunkptr) (((char *) (p)) - prev_size (p)))

/* Treat space at ptr + offset as a chunk */
#define chunk_at_offset(p, s)  ((mchunkptr) (((char *) (p)) + (s)))

/* extract p's inuse bit */
#define inuse(p)							      \
  ((((mchunkptr) (((char *) (p)) + chunksize (p)))->mchunk_size) & PREV_INUSE)

/* set/clear chunk as being inuse without otherwise disturbing */
#define set_inuse(p)							      \
  ((mchunkptr) (((char *) (p)) + chunksize (p)))->mchunk_size |= PREV_INUSE

#define clear_inuse(p)							      \
  ((mchunkptr) (((char *) (p)) + chunksize (p)))->mchunk_size &= ~(PREV_INUSE)


/* check/set/clear inuse bits in known places */
#define inuse_bit_at_offset(p, s)					      \
  (((mchunkptr) (((char *) (p)) + (s)))->mchunk_size & PREV_INUSE)

#define set_inuse_bit_at_offset(p, s)					      \
  (((mchunkptr) (((char *) (p)) + (s)))->mchunk_size |= PREV_INUSE)

#define clear_inuse_bit_at_offset(p, s)					      \
  (((mchunkptr) (((char *) (p)) + (s)))->mchunk_size &= ~(PREV_INUSE))


/* Set size at head, without disturbing its use bit */
#define set_head_size(p, s)  ((p)->mchunk_size = (((p)->mchunk_size & SIZE_BITS) | (s)))

/* Set size/use field */
#define set_head(p, s)       ((p)->mchunk_size = (s))

/* Set size at footer (only when chunk is not in use) */
#define set_foot(p, s)       (((mchunkptr) ((char *) (p) + (s)))->mchunk_prev_size = (s))

#pragma GCC poison mchunk_size
#pragma GCC poison mchunk_prev_size

/* This is the size of the real usable data in the chunk.  Not valid for
   dumped heap chunks.  */
#define memsize(p) (chunksize (p) - CHUNK_HDR_SZ + SIZE_SZ)

/* Huge page used for an mmap chunk.  */
#define MMAP_HP 0x1

/* Return whether an mmap chunk uses huge pages.  */
static __always_inline bool
mmap_is_hp (mchunkptr p)
{
  return prev_size (p) & MMAP_HP;
}

/* Return the mmap chunk's offset from mmap base.  */
static __always_inline size_t
mmap_base_offset (mchunkptr p)
{
  return prev_size (p) & ~MMAP_HP;
}

/* Return pointer to mmap base from a chunk with IS_MMAPPED set.  */
static __always_inline uintptr_t
mmap_base (mchunkptr p)
{
  return (uintptr_t) p - mmap_base_offset (p);
}

/* Return total mmap size of a chunk with IS_MMAPPED set.  */
static __always_inline size_t
mmap_size (mchunkptr p)
{
  return mmap_base_offset (p) + chunksize (p) + CHUNK_HDR_SZ;
}

/* Return a new chunk from an mmap.  */
static __always_inline mchunkptr
mmap_set_chunk (uintptr_t mmap_base, size_t mmap_size, size_t offset, bool is_hp)
{
  mchunkptr p = (mchunkptr) (mmap_base + offset);
  prev_size (p) = offset | (is_hp ? MMAP_HP : 0);
  set_head (p, (mmap_size - offset - CHUNK_HDR_SZ) | IS_MMAPPED);
  return p;
}

/*
   -------------------- Internal data structures --------------------

   All internal state is held in an instance of malloc_state defined
   below. There are no other static variables, except in two optional
   cases:
 * If USE_MALLOC_LOCK is defined, the mALLOC_MUTEx declared above.
 * If mmap doesn't support MAP_ANONYMOUS, a dummy file descriptor
     for mmap.

   Beware of lots of tricks that minimize the total bookkeeping space
   requirements. The result is a little over 1K bytes (for 4byte
   pointers and size_t.)
 */

/*
   Bins

    An array of bin headers for free chunks. Each bin is doubly
    linked.  The bins are approximately proportionally (log) spaced.
    There are a lot of these bins (128). This may look excessive, but
    works very well in practice.  Most bins hold sizes that are
    unusual as malloc request sizes, but are more usual for fragments
    and consolidated sets of chunks, which is what these bins hold, so
    they can be found quickly.  All procedures maintain the invariant
    that no consolidated chunk physically borders another one, so each
    chunk in a list is known to be preceded and followed by either
    inuse chunks or the ends of memory.

    Chunks in bins are kept in size order, with ties going to the
    approximately least recently used chunk. Ordering isn't needed
    for the small bins, which all contain the same-sized chunks, but
    facilitates best-fit allocation for larger chunks. These lists
    are just sequential. Keeping them in order almost never requires
    enough traversal to warrant using fancier ordered data
    structures.

    Chunks of the same size are linked with the most
    recently freed at the front, and allocations are taken from the
    back.  This results in LRU (FIFO) allocation order, which tends
    to give each chunk an equal opportunity to be consolidated with
    adjacent freed chunks, resulting in larger free chunks and less
    fragmentation.

    To simplify use in double-linked lists, each bin header acts
    as a malloc_chunk. This avoids special-casing for headers.
    But to conserve space and improve locality, we allocate
    only the fd/bk pointers of bins, and then use repositioning tricks
    to treat these as the fields of a malloc_chunk*.
 */

typedef struct malloc_chunk *mbinptr;

/* addressing -- note that bin_at(0) does not exist */
#define bin_at(m, i) \
  (mbinptr) (((char *) &((m)->bins[((i) - 1) * 2]))			      \
             - offsetof (struct malloc_chunk, fd))

/* analog of ++bin */
#define next_bin(b)  ((mbinptr) ((char *) (b) + (sizeof (mchunkptr) << 1)))

/* Reminders about list directionality within bins */
#define first(b)     ((b)->fd)
#define last(b)      ((b)->bk)

/*
   Indexing

    Bins for sizes < 512 bytes contain chunks of all the same size, spaced
    8 bytes apart. Larger bins are approximately logarithmically spaced:

    64 bins of size       8
    32 bins of size      64
    16 bins of size     512
     8 bins of size    4096
     4 bins of size   32768
     2 bins of size  262144
     1 bin  of size what's left

    There is actually a little bit of slop in the numbers in bin_index
    for the sake of speed. This makes no difference elsewhere.

    The bins top out around 1MB because we expect to service large
    requests via mmap.

    Bin 0 does not exist.  Bin 1 is the unordered list; if that would be
    a valid chunk size the small bins are bumped up one.
 */

#define NBINS             128
#define NSMALLBINS         64
#define SMALLBIN_WIDTH    MALLOC_ALIGNMENT
#define SMALLBIN_CORRECTION (MALLOC_ALIGNMENT > CHUNK_HDR_SZ)
#define MIN_LARGE_SIZE    ((NSMALLBINS - SMALLBIN_CORRECTION) * SMALLBIN_WIDTH)

#define in_smallbin_range(sz)  \
  ((unsigned long) (sz) < (unsigned long) MIN_LARGE_SIZE)

#define smallbin_index(sz) \
  ((SMALLBIN_WIDTH == 16 ? (((unsigned) (sz)) >> 4) : (((unsigned) (sz)) >> 3))\
   + SMALLBIN_CORRECTION)

#define largebin_index_32(sz)                                                \
  (((((unsigned long) (sz)) >> 6) <= 38) ?  56 + (((unsigned long) (sz)) >> 6) :\
   ((((unsigned long) (sz)) >> 9) <= 20) ?  91 + (((unsigned long) (sz)) >> 9) :\
   ((((unsigned long) (sz)) >> 12) <= 10) ? 110 + (((unsigned long) (sz)) >> 12) :\
   ((((unsigned long) (sz)) >> 15) <= 4) ? 119 + (((unsigned long) (sz)) >> 15) :\
   ((((unsigned long) (sz)) >> 18) <= 2) ? 124 + (((unsigned long) (sz)) >> 18) :\
   126)

#define largebin_index_32_big(sz)                                            \
  (((((unsigned long) (sz)) >> 6) <= 45) ?  49 + (((unsigned long) (sz)) >> 6) :\
   ((((unsigned long) (sz)) >> 9) <= 20) ?  91 + (((unsigned long) (sz)) >> 9) :\
   ((((unsigned long) (sz)) >> 12) <= 10) ? 110 + (((unsigned long) (sz)) >> 12) :\
   ((((unsigned long) (sz)) >> 15) <= 4) ? 119 + (((unsigned long) (sz)) >> 15) :\
   ((((unsigned long) (sz)) >> 18) <= 2) ? 124 + (((unsigned long) (sz)) >> 18) :\
   126)

// XXX It remains to be seen whether it is good to keep the widths of
// XXX the buckets the same or whether it should be scaled by a factor
// XXX of two as well.
#define largebin_index_64(sz)                                                \
  (((((unsigned long) (sz)) >> 6) <= 48) ?  48 + (((unsigned long) (sz)) >> 6) :\
   ((((unsigned long) (sz)) >> 9) <= 20) ?  91 + (((unsigned long) (sz)) >> 9) :\
   ((((unsigned long) (sz)) >> 12) <= 10) ? 110 + (((unsigned long) (sz)) >> 12) :\
   ((((unsigned long) (sz)) >> 15) <= 4) ? 119 + (((unsigned long) (sz)) >> 15) :\
   ((((unsigned long) (sz)) >> 18) <= 2) ? 124 + (((unsigned long) (sz)) >> 18) :\
   126)

#define largebin_index(sz) \
  (SIZE_SZ == 8 ? largebin_index_64 (sz)                                     \
   : MALLOC_ALIGNMENT == 16 ? largebin_index_32_big (sz)                     \
   : largebin_index_32 (sz))

#define bin_index(sz) \
  ((in_smallbin_range (sz)) ? smallbin_index (sz) : largebin_index (sz))

static inline void trim_note_unlink (mstate av, mchunkptr p);
static inline void line_note_unlink (mstate av, mchunkptr p);

/* Take a chunk off a bin list.  Inline, because malloc and free of
   blocks that do not fit in the per-thread cache use it all the time.  */
static __always_inline void
unlink_chunk (mstate av, mchunkptr p)
{
  if (chunksize (p) != prev_size (next_chunk (p)))
    malloc_printerr ("corrupted size vs. prev_size");

  mchunkptr fd = p->fd;
  mchunkptr bk = p->bk;

  if (__glibc_unlikely (fd->bk != p || bk->fd != p))
    malloc_printerr ("corrupted double-linked list");

  fd->bk = bk;
  bk->fd = fd;
  if (in_smallbin_range (chunksize_nomask (p)))
    return;
  line_note_unlink (av, p);
  if (p->fd_nextsize != NULL)
    {
      if (p->fd_nextsize->bk_nextsize != p
	  || p->bk_nextsize->fd_nextsize != p)
	malloc_printerr ("corrupted double-linked list (not small)");

      if (fd->fd_nextsize == NULL)
	{
	  if (p->fd_nextsize == p)
	    fd->fd_nextsize = fd->bk_nextsize = fd;
	  else
	    {
	      fd->fd_nextsize = p->fd_nextsize;
	      fd->bk_nextsize = p->bk_nextsize;
	      p->fd_nextsize->bk_nextsize = fd;
	      p->bk_nextsize->fd_nextsize = fd;
	    }
	}
      else
	{
	  p->fd_nextsize->bk_nextsize = p->bk_nextsize;
	  p->bk_nextsize->fd_nextsize = p->fd_nextsize;
	}
    }
}

/*
   Unsorted chunks

    All remainders from chunk splits, as well as all returned chunks,
    are first placed in the "unsorted" bin. They are then placed
    in regular bins after malloc gives them ONE chance to be used before
    binning. So, basically, the unsorted_chunks list acts as a queue,
    with chunks being placed on it in free,
    and taken off (to be either used or placed in bins) in malloc.

    The NON_MAIN_ARENA flag is never set for unsorted chunks, so it
    does not have to be taken into account in size comparisons.
 */

/* The otherwise unindexable 1-bin is used to hold unsorted chunks. */
#define unsorted_chunks(M)          (bin_at (M, 1))

/*
   Top

    The top-most available chunk (i.e., the one bordering the end of
    available memory) is treated specially. It is never included in
    any bin, is used only if no other chunk is available, and is
    released back to the system if it is very large (see
    M_TRIM_THRESHOLD).  Because top initially
    points to its own bin with initial zero size, thus forcing
    extension on the first malloc request, we avoid having any special
    code in malloc to check whether it even exists yet. But we still
    need to do so when getting memory from system, so we make
    initial_top treat the bin as a legal but unusable chunk during the
    interval between initialization and the first call to
    sysmalloc. (This is somewhat delicate, since it relies on
    the 2 preceding words to be zero during this interval as well.)
 */

/* Conveniently, the unsorted bin can be used as dummy top on first call */
#define initial_top(M)              (unsorted_chunks (M))

/*
   Binmap

    To help compensate for the large number of bins, a one-level index
    structure is used for bin-by-bin searching.  `binmap' is a
    bitvector recording whether bins are definitely empty so they can
    be skipped over during during traversals.  The bits are NOT always
    cleared as soon as bins are empty, but instead only
    when they are noticed to be empty during traversal in malloc.
 */

/* Conservatively use 32 bits per map word, even if on 64bit system */
#define BINMAPSHIFT      5
#define BITSPERMAP       (1U << BINMAPSHIFT)
#define BINMAPSIZE       (NBINS / BITSPERMAP)

#define idx2block(i)     ((i) >> BINMAPSHIFT)
#define idx2bit(i)       ((1U << ((i) & ((1U << BINMAPSHIFT) - 1))))

#define mark_bin(m, i)    ((m)->binmap[idx2block (i)] |= idx2bit (i))
#define unmark_bin(m, i)  ((m)->binmap[idx2block (i)] &= ~(idx2bit (i)))
#define get_binmap(m, i)  ((m)->binmap[idx2block (i)] & idx2bit (i))


/*
   ATTEMPT_TRIMMING_THRESHOLD is the size of a chunk in free()
   that may attempt trimming of an arena's heap. This is a heuristic, so the
   exact value should not matter too much. It is defined at half the default
   trim threshold as a compromise heuristic to only attempt trimming if it is
   likely to release a significant amount of memory.
 */

#define ATTEMPT_TRIMMING_THRESHOLD  (65536UL)

/*
   Release of idle free pages (glibc.malloc.trim_overhead).

   Free chunks of at least TRIM_MIN_SIZE bytes record when they became
   free; a chunk that free merges with free neighbours keeps the record
   of its largest part, see trim_note_free.  Once such a chunk has stayed
   free for longer than the trim delay of its arena, its whole pages are
   returned to the system, the same way malloc_trim does it.

   Each arena chooses its own delay.  It counts how many pages are used
   again and how long they had been free before, in a histogram with
   TRIM_BUCKETS buckets: bucket I counts pages that had been free for
   2^I to 2^(I+1) - 1 milliseconds, bucket 0 also counts shorter times
   and the last bucket also counts longer times.  At the end of each
   window of TRIM_WINDOW milliseconds, the arena picks the shortest
   delay that fits the fault budget.  It can wait longer to avoid
   repeatedly discarding pages with short reuse times, see
   trim_choose_delay.  Search and release costs are paid from the same
   credit.  Older windows count half as much as newer ones, so the
   arena follows changes in the program.

   The time to fault in a released page depends on the system and on
   what the program does: faults that come one after another, as when
   a busy program uses memory again, can be many times cheaper than a
   fault after the program has been idle.  So it is measured where it
   happens, when the program allocates memory that has been released.

   The budget covers the time spent looking for idle chunks and in
   madvise, and the faults on released pages that the arena counts.  It
   does not cover the time to keep the records, which free and malloc
   spend whenever they create or split a free chunk of TRIM_MIN_SIZE
   bytes or more, nor costs that fall on other threads, such as TLB
   flushes on other CPUs when pages are released.  Release a large
   chunk from its end in steps, leaving its beginning available for
   malloc.  Size each step from recent successful calls to madvise in
   this arena.  A call already in progress can still exceed its time
   allowance.  Charge all the time spent, including failed attempts.

   The budget is not divided between arenas.  The number of arenas
   never goes down, so a program that once had many threads would keep
   almost no budget in the arena that it still uses.

   Pages are only released when free or realloc frees a chunk of
   TRIM_MIN_SIZE bytes or more, since malloc has no timer.  A program
   that stops freeing such chunks keeps its idle memory until it does
   again or calls malloc_trim.
 */

/* TO LEARN: the smallest free chunk of which pages are released.  64 KiB, from
   glibc, where a free chunk of this size makes free look at the top chunk.
   With pages of 64 KiB, a chunk of this size has at most one whole page.
   From: the memory in smaller free chunks, and the time that releasing them
   takes.  */
#define TRIM_MIN_SIZE     ATTEMPT_TRIMMING_THRESHOLD
#define TRIM_BUCKETS      12
#define TRIM_DELAY_MAX    (1U << (TRIM_BUCKETS - 1))
#define TRIM_DELAY_NEVER  UINT32_MAX
#define TRIM_WINDOW       1000
/* Longest time a window counts for, in milliseconds.  */
#define TRIM_PAUSE_MAX    (2 * TRIM_WINDOW)
/* Largest number of pages to time for one measurement of the fault
   cost.  The first faults after the program has been idle cost several
   times more than the ones after them, so a measurement over few pages
   makes released memory look too expensive to release.  The pages are
   ones that the allocation or the free chunk holds, which the program
   will usually touch anyway; if it does not, a measurement keeps up to
   this many pages resident that it would not have used.  */
#define TRIM_FAULT_PAGES  32
/* Largest number of free chunks to look at for an estimate of the fault
   cost, and of those whose pages cannot be released.  */
#define TRIM_PROBE_CHUNKS 64
#define TRIM_PROBE_FAILURES 4
/* Recheck the fault cost after this many windows without a sample
   when the delay prevents the program from using released pages.  */
#define TRIM_RECHECK_WINDOWS 8
/* Number of chunks to look at between two readings of the clock while
   looking for idle chunks.  */
#define TRIM_CLOCK_CHUNKS 16
/* Largest number of large frees that do not call trim_release_idle
   after one that read the clock, see trim_release_idle.  */
/* TO LEARN: used by line_after_free and small.c too: calls to skip at most
   before the next look at the clock.  An estimate: how many are skipped is
   learned from whether the clock has gone on, in small.c also from how far, see
   SMALL_READS, and this is only the limit.  */
#define TRIM_SKIP_MAX     256
/* The budget that an arena has not spent is kept, up to the budget of
   this many windows, so that the memory freed after a peak is released
   sooner than at the rate of the budget.  */
#define TRIM_CREDIT_WINDOWS 10
/* The faults of memory that is used again are measured once this many
   released pages have been used again in a window, see
   trim_should_sample.  */
#define TRIM_SAMPLE_AFTER (4 * TRIM_FAULT_PAGES)
/* Use up to this many milliseconds of credit per scan.  Recheck the
   time before each part of a chunk, even within one scan.  */
#define TRIM_ATTEMPT_MS   100
#define TRIM_SCAN_NS      1000000ULL

/*
   NONCONTIGUOUS_BIT indicates that MORECORE does not return contiguous
   regions.  Otherwise, contiguity is exploited in merging together,
   when possible, results from consecutive MORECORE calls.

   The initial value comes from MORECORE_CONTIGUOUS, but is
   changed dynamically if mmap is ever used as an sbrk substitute.
 */

#define NONCONTIGUOUS_BIT     (2U)

#define contiguous(M)          (((M)->flags & NONCONTIGUOUS_BIT) == 0)
#define set_noncontiguous(M)   ((M)->flags |= NONCONTIGUOUS_BIT)
#define set_contiguous(M)      ((M)->flags &= ~NONCONTIGUOUS_BIT)


/*
   ----------- Internal state representation and initialization -----------
 */


/* The most uses that are remembered.
   TO LEARN: not needed.  An estimate: if there are more, the two closest ones
   are joined, and each takes 48 bytes in each arena.  line_prepare looks at
   as many chunks at a time, also an estimate, so that the arena is not locked
   for long.  */
#define LINE_USES 64

struct malloc_state
{
  /* Serialize access.  */
  __libc_lock_define (, mutex);

  /* Flags  */
  int flags;

  /* Base of the topmost chunk -- not otherwise kept in a bin */
  mchunkptr top;

  /* The remainder from the most recent split of a small request */
  mchunkptr last_remainder;

  /* Normal bins packed as described above */
  mchunkptr bins[NBINS * 2 - 2];

  /* Bitmap of bins */
  unsigned int binmap[BINMAPSIZE];

  /* Linked list */
  struct malloc_state *next;

  /* Linked list for free arenas.  Access to this field is serialized
     by free_list_lock in arena.c.  */
  struct malloc_state *next_free;

  /* Number of threads attached to this arena.  0 if the arena is on
     the free list.  Access to this field is serialized by
     free_list_lock in arena.c.  */
  INTERNAL_SIZE_T attached_threads;

  /* Memory allocated from the system in this arena.  */
  INTERNAL_SIZE_T system_mem;
  INTERNAL_SIZE_T max_system_mem;

  /* Release of idle free pages, see TRIM_MIN_SIZE.  */
  /* Pages used again, by how long they had been free, summed over past
     windows.  Each window counts half as much as the next one.  */
  uint32_t trim_reused[TRIM_BUCKETS];
  /* Pages used again in this window after they had been released.  */
  uint32_t trim_refaulted;
  /* Of those, the pages that had been free for the delay or longer.  */
  uint32_t trim_refaulted_late;
  /* Released pages used again in the current reuse, see
     trim_should_sample.  64 bits, so that a reuse that goes on for good
     does not stop the count, and with it the doubling of
     trim_next_sample.  */
  uint64_t trim_since_sample;
  /* When a released page was last used again, in milliseconds.  */
  uint64_t trim_last_refault;
  /* Released pages used again in the current reuse at which to measure
     the faults next.  */
  uint64_t trim_next_sample;
  /* Time a free chunk stays unused before its pages are released, in
     milliseconds.  0 until the arena first uses this feature.  */
  uint32_t trim_delay;
  /* Time to fault in one released page, in nanoseconds, as estimated
     from the measurements so far.  0 until it has been measured.  */
  uint32_t trim_fault_cost;
  /* Time of the last measurement of the fault cost on memory that the
     program uses again, in milliseconds.  0 if there has been none.  */
  uint64_t trim_last_sample;
  /* Pages of the top chunk that were released while they were part of a
     free chunk, from trim_top_start to trim_top_end, and the time that
     chunk became free, in milliseconds.  Their reuse is counted when the
     top chunk is used.  */
  uintptr_t trim_top_start;
  uintptr_t trim_top_end;
  uint64_t trim_top_freed;
  /* Time read by trim_note_free, in milliseconds, for the call of
     trim_release_idle that follows in the same free.  0 if none.  */
  uint64_t trim_free_time;
  /* Free chunk that trim_measure_fault last wrote to, so that callers
     can tell whether it wrote to a given chunk.  Callers clear it before
     they look.  */
  mchunkptr trim_probed;
  /* Set while _int_memalign allocates more than it needs.  The reuse of
     that memory is not counted then; instead, the record of the memory
     taken is held, the time it became free, whether it was released and
     the range of its pages that can have been released, so that
     _int_memalign counts the part it returns.  trim_held_to is 0 if
     nothing is held.  trim_held_top says whether the memory came from
     the top chunk.  */
  bool trim_no_count;
  bool trim_held_top;
  /* Whether the arena took unreleased pages since the last check,
     and whether any were free before this window.  trim_resume_until
     is the time to resume scanning in ms from trim_window_start,
     or zero when no scan is deferred.  */
  bool trim_took_pages;
  bool trim_took_old_pages;
  /* Whether to try releasing pages earlier to get a new fault sample.
     Stop on a sample or at the end of this window.  */
  bool trim_trial;
  uint16_t trim_resume_until;
  uint64_t trim_held_freed;
  uintptr_t trim_held_from;
  uintptr_t trim_held_to;
  /* The released part of the held range ends at trim_held_to.  */
  uintptr_t trim_held_released_from;
  /* Next bin to look at for idle chunks, and the chunk to go on from in
     a large bin, or NULL to start from its last one.  The chunk can be
     the bin itself if nothing is left to look at.  Look at the unsorted
     bin from its first chunk if TRIM_FROM_FRONT.  */
  int trim_next_bin;
  mchunkptr trim_next_chunk;
  bool trim_from_front;
  /* Whether the next probe for the fault cost looks at the bins from
     their first chunks, and the bin it starts at (0 at first,
     for the unsorted bin).  */
  bool trim_probe_front;
  /* Early releases in pages, saturated at TRIM_SAMPLE_AFTER.
     Keep this count until the next sample or trial.  Reuse may
     come after the end of the window that allowed the releases.  */
  uint16_t trim_trial_pages;
  int trim_probe_bin;
  /* Count windows without a sample up to TRIM_RECHECK_WINDOWS.  */
  uint16_t trim_stale_windows;
  /* The last scan ran out of time while still releasing pages.  */
  bool trim_backlog;
  /* Whether the arena has made a decision during its initial window.  */
  bool trim_started;
  /* When trim_credit was last earned, in milliseconds.  */
  uint64_t trim_credit_time;
  /* The budget earned and not yet spent, in nanoseconds.  It is earned
     at the rate of the budget, up to TRIM_CREDIT_WINDOWS windows of it,
     and spent on releasing pages, on the probe, and on the page faults
     of memory that is used again after it was released.  It can go below
     zero, and then nothing is released until it is above zero again.  */
  int64_t trim_credit;
  /* Minimum interval between scans, in milliseconds, based on
     how much time was spent looking for idle pages.  */
  uint32_t trim_search_wait;
  /* Unspent nanoseconds of a scan split across several frees.  */
  uint32_t trim_scan_left;
  /* Estimated nanoseconds per page and mean absolute prediction error.  */
  uint32_t trim_release_cost;
  uint32_t trim_release_error;
  /* Largest number of pages covered by a successful probe.  */
  uint32_t trim_probe_pages;
  /* Per-page cost weighted by time spent in the kernel.  */
  uint32_t trim_release_guard;
  /* End of an unfinished release, and time available between
     checks during that release, in nanoseconds.  */
  uint64_t trim_partial_end;
  uint32_t trim_spare;
  uint32_t trim_previous_spare;
  /* Start of this window and time of the last release, in
     milliseconds.  */
  uint64_t trim_window_start;
  uint64_t trim_last_release;
  /* Time spent releasing pages in this window, including the search
     for idle chunks, in nanoseconds.  */
  uint64_t trim_release_time;
  /* The same sums over past windows as for trim_reused, of the time
     spent releasing pages, in nanoseconds, and of the length of the
     windows, in milliseconds.  */
  uint64_t trim_past_release_time;
  uint64_t trim_past_window_time;
  /* Number of large frees that may still skip trim_release_idle, the
     number to skip after the next reading of the clock, and the time it
     last read, in milliseconds.  */
  int trim_skip;
  int trim_skip_next;
  uint64_t trim_clock_time;
  /* Pages used again that had not been released and that became free at
     time trim_pending_freed, in milliseconds, not yet counted in
     trim_reused, see trim_count_alloc.  */
  uint32_t trim_pending_pages;
  uint64_t trim_pending_freed;

  /* Free chunks of TRIM_MIN_SIZE bytes or more are kept in two trees by
     address instead of the bins, those below LINE in the first.  The
     lowest chunk that fits is used first, so that the memory in use stays
     together, and only pages at LINE or above are released, from the
     highest address down.  All chunks of the first tree are below those
     of the second.  */
  struct line_node *line_root[2];
  INTERNAL_SIZE_T line_free;		/* Bytes in the trees.  */
  size_t line_count;			/* Chunks in the trees.  */
  uintptr_t line;
  /* After a failed release, look below this address before retrying it.
     A numerical boundary survives the removal or merging of its chunk.  */
  uintptr_t line_retry_before;
  uintptr_t line_high;			/* End of the highest use of the trees since
					   LINE_CLOCK.  */
  uintptr_t line_top;			/* End of the highest use of the top chunk
					   since LINE_CLOCK that it had to grow
					   for.  */
  INTERNAL_SIZE_T line_peak;		/* Most bytes in use since LINE_CLOCK.  */
  INTERNAL_SIZE_T line_released;	/* Bytes released in the trees.  */
  uintptr_t line_rest;			/* The pages of the free chunk that
					   line_outside returns are released from
					   here on.  */
  uintptr_t line_cut;			/* Its start when that was last recorded in
					   LINE_HIGH.  */
  /* When the program last used how much, from the most to the least and
     from the oldest to the newest.  HIGH is the end of the highest use of
     the trees since the entry before, and TOP that of the top chunk.  */
  struct
  {
    INTERNAL_SIZE_T used;
    uintptr_t high;
    uint64_t high_time;			/* When that was, in ms.  */
    uintptr_t top;
    uint64_t top_time;			/* When it grew for that, in ms.  */
    uint64_t time;			/* In ms, as is LINE_CLOCK.  */
  } line_uses[LINE_USES];
  int line_use_count;
  INTERNAL_SIZE_T line_keep;		/* Bytes to keep, whether in use or not.  */
  INTERNAL_SIZE_T line_again;		/* Most bytes in use when memory was needed
					   again soon after its release.  */
  uint64_t line_trust;			/* When LINE_AGAIN can be lowered, in ms.  */
  uint64_t line_doubt;			/* How long it is kept after such a mistake.
					   Doubles with each one.  */
  INTERNAL_SIZE_T line_idle;		/* Most bytes in use that were not needed
					   again for LINE_INTERVAL.  */
  INTERNAL_SIZE_T line_back;		/* Bytes in use before less was kept, until
					   they are in use again, or 0.  */
  INTERNAL_SIZE_T line_low;		/* Least bytes kept since.  */
  uint64_t line_back_time;		/* When they were last in use.  */
  uint64_t line_gaps[3];		/* The last times until they were in use
					   again, in ms.  */
  unsigned int line_gap_count;
  uintptr_t line_ready;			/* Free memory before this is ready for that.  */
  /* TO LEARN: the 3 here and in line_gaps are not to be learned: the smallest
     number with which one measurement that was disturbed does not count.  */
  uint64_t line_costs[3];		/* The last measurements of the time to
					   release 1024 pages and to get them back,
					   in ns.  */
  unsigned int line_cost_count;
  uint64_t line_clock;
  int line_skip;			/* Calls to skip before the next clock reading.  */
  int line_skip_next;
  uint64_t line_next;			/* When to release again, in ns.  */
  uint64_t line_ended;			/* When the last thread ended, or 0.  */
  uint64_t line_seen;			/* LINE_CLOCK when small_release_ended
					   was here.  */

  bool huge;				/* A heap was opened in steps of a whole huge
					   page.  */
  bool no_mmap;				/* A slab is being allocated: sysmalloc must
					   not use mmap for a chunk of its own, nor
					   have the new heap trimmed.  */
};

struct malloc_par
{
  /* Tunable parameters */
  unsigned long trim_threshold;
  INTERNAL_SIZE_T top_pad;
  INTERNAL_SIZE_T mmap_threshold;
  INTERNAL_SIZE_T arena_test;
  INTERNAL_SIZE_T arena_max;
  /* Extra time that may be spent releasing idle free pages, in tenths
     of a percent of the elapsed time.  0 disables it.  */
  int trim_overhead;

  /* Transparent Large Page support.  */
  enum thp_mode_t thp_mode;
  INTERNAL_SIZE_T thp_pagesize;
  /* A value different than 0 means to align mmap allocation to hp_pagesize
     add hp_flags on flags.  */
  INTERNAL_SIZE_T hp_pagesize;
  int hp_flags;

  /* Memory map support */
  int n_mmaps;
  int n_mmaps_max;
  int max_n_mmaps;
  /* the mmap_threshold is dynamic, until the user sets
     it manually, at which point we need to disable any
     dynamic behavior. */
  int no_dyn_threshold;
  /* The user has set the trim_threshold.  */
  bool trim_threshold_set;

  /* Statistics */
  INTERNAL_SIZE_T mmapped_mem;
  INTERNAL_SIZE_T max_mmapped_mem;

  /* First address handed out by MORECORE/sbrk.  */
  char *sbrk_base;

#if USE_TCACHE
  /* Maximum number of small buckets to use.  */
  size_t tcache_small_bins;
  size_t tcache_max_bytes;
  /* Maximum number of chunks in each bucket.  */
  size_t tcache_count;
#endif
};

/* There are several instances of this struct ("arenas") in this
   malloc.  If you are adapting this malloc in a way that does NOT use
   a static or mmapped malloc_state, you MUST explicitly zero-fill it
   before using. This malloc relies on the property that malloc_state
   is initialized to all zeroes (as is true of C statics).  */

static struct malloc_state main_arena =
{
  .mutex = _LIBC_LOCK_INITIALIZER,
  .next = &main_arena,
  .attached_threads = 1
};

/* There is only one instance of the malloc parameters.  */

static struct malloc_par mp_ =
{
  .top_pad = DEFAULT_TOP_PAD,
  .n_mmaps_max = DEFAULT_MMAP_MAX,
  .mmap_threshold = DEFAULT_MMAP_THRESHOLD,
  .trim_threshold = DEFAULT_TRIM_THRESHOLD,
  .arena_test = sizeof (long) == 4 ? 2 : 8,
  .thp_mode = thp_mode_unknown
#if USE_TCACHE
  ,
  .tcache_count = TCACHE_FILL_COUNT,
  .tcache_small_bins = TCACHE_SMALL_BINS,
  .tcache_max_bytes = MAX_TCACHE_SMALL_SIZE + 1,
#endif
};

/*
   Initialize a malloc_state struct.

   This is called from __ptmalloc_init () or from _int_new_arena ()
   when creating a new arena.
 */

static void
malloc_init_state (mstate av)
{
  int i;
  mbinptr bin;

  /* Establish circular links for normal bins */
  for (i = 1; i < NBINS; ++i)
    {
      bin = bin_at (av, i);
      bin->fd = bin->bk = bin;
    }

#if MORECORE_CONTIGUOUS
  if (av != &main_arena)
#endif
  set_noncontiguous (av);

  av->top = initial_top (av);
  av->line = UINTPTR_MAX;
}

/*
   Other internal utilities operating on mstates
 */

static void *sysmalloc (INTERNAL_SIZE_T, mstate);
static int      systrim (size_t, mstate);
static void     trim_top (mstate);


/* -------------- Early definitions for debugging hooks ---------------- */

/* This function is called from the arena shutdown hook, to free the
   thread cache (if it exists).  */
static void tcache_thread_shutdown (void);

/* ------------------ Testing support ----------------------------------*/

static int perturb_byte;

static void
alloc_perturb (char *p, size_t n)
{
  if (__glibc_unlikely (perturb_byte))
    memset (p, perturb_byte ^ 0xff, n);
}

static void
free_perturb (char *p, size_t n)
{
  if (__glibc_unlikely (perturb_byte))
    memset (p, perturb_byte, n);
}



#include <stap-probe.h>

/* ----------- Routines dealing with transparent huge pages ----------- */

static inline void
madvise_thp (void *p, INTERNAL_SIZE_T size)
{
#ifdef MADV_HUGEPAGE

  /* Only use __madvise if the system is using 'madvise' mode and the size
     is at least a huge page, otherwise the call is wasteful. */
  if (mp_.thp_mode != thp_mode_madvise || size < mp_.thp_pagesize)
    return;

  /* Linux requires the input address to be page-aligned, and unaligned
     inputs happens only for initial data segment.  */
  if (__glibc_unlikely (!PTR_IS_ALIGNED (p, GLRO (dl_pagesize))))
    {
      void *q = PTR_ALIGN_UP (p, GLRO (dl_pagesize));
      size -= PTR_DIFF (q, p);
      p = q;
    }

  __madvise (p, size, MADV_HUGEPAGE);
#endif
}

/* ------------------ Release of idle free pages ---------------------- */

/* Free chunks of at least TRIM_MIN_SIZE bytes keep this record after
   their bin links.  TIME is when the chunk became free, in
   milliseconds, shifted left by two.  The low bits distinguish a
   fresh chunk, a released chunk, a released suffix and a pass that
   needs a retry.  CHECK is TIME xor the address of the chunk, so that
   stale data is not taken for a record.

   Stale data can still match, with a chance of 2^-64, and some paths
   below leave a record that is out of date on purpose.  A wrong record
   only makes the counts wrong, or releases pages late or twice: records
   are only written to free memory, and pages are only written to while
   they are free or are being allocated and not yet returned to the
   program, whose contents malloc does not promise.  */
struct trim_record
{
  uint64_t time;
  uint64_t check;
};

#define trim_record_at(p) \
  ((struct trim_record *) ((char *) (p) + sizeof (struct malloc_chunk)))

/* Number of bytes at the start of a free chunk that are never
   released.  */
#define TRIM_KEEP (sizeof (struct malloc_chunk) + sizeof (struct trim_record))

/* Both PARTIAL and RETRY carry a position.  Only RELEASED, with
   neither kind of position, means that all pages were released.  */
#define TRIM_RELEASED 1
#define TRIM_PARTIAL 2
#define TRIM_RETRY (TRIM_PARTIAL | TRIM_RELEASED)
#define TRIM_FLAGS (TRIM_PARTIAL | TRIM_RELEASED)

/* Only an unfinished pass uses this extra word.  It counts complete
   pages from the high end.  At least one page remains in front, so
   even if the word starts on a page boundary it is outside the next
   step until the final call, which can discard it.  Keep TRIM_KEEP
   unchanged for malloc_trim too.  */
#define trim_progress_pages(p) \
  (*(size_t *) ((char *) (p) + TRIM_KEEP))

/* Recover the next scan position within the current chunk.  A failed
   malloc_trim can discard the first page and clear the count.  In that
   case, or if the count no longer fits, start from the high end.  */
static inline uintptr_t
trim_scan_position (mchunkptr p, uintptr_t first, uintptr_t end, size_t ps)
{
  if ((trim_record_at (p)->time & TRIM_PARTIAL) != 0 && first < end)
    {
      size_t pages = trim_progress_pages (p);
      if (pages < (end - first) / ps)
	return end - pages * ps;
    }
  return end;
}

/* Only a pass without gaps proves that the suffix was released.
   A retry cursor is for scanning only.  Discard it on a split or
   merge and conservatively count the pages as still resident.  */
static inline uintptr_t
trim_prefix_end (mchunkptr p, uintptr_t first, uintptr_t end, size_t ps)
{
  if ((trim_record_at (p)->time & TRIM_FLAGS) != TRIM_PARTIAL)
    return end;
  return trim_scan_position (p, first, end, ps);
}

static __always_inline bool
trim_enabled (void)
{
  return false;
}

static __always_inline bool
line_enabled (void)
{
  return mp_.trim_overhead != 0;
}

/* The top chunk is kept and trimmed like other free memory, unless the user
   has set a trim threshold.  */
static __always_inline bool
line_top_enabled (void)
{
  return line_enabled () && !mp_.trim_threshold_set;
}

/* A free chunk in a tree of its arena.  A tree is ordered by address and
   is a heap by KEY, a hash of the address, which keeps it balanced.  */
struct line_node
{
  struct malloc_chunk chunk;		/* FD and BK point to the chunk itself.  */
  struct line_node *child[2];
  struct line_node *parent;
  INTERNAL_SIZE_T max;			/* Largest chunk in this subtree.  */
  uintptr_t released;			/* The pages from here on are released.  */
  uint32_t key;
  uint16_t pieces;			/* Largest slab for which there is a place in
					   a chunk of this subtree.  */
  bool dirty;				/* This subtree has pages to release.  */
};

/* The slabs of small.c start at multiples of this and are multiples of it.
   TO LEARN: not possible, since each free shifts by it.  The largest page
   size of arm64, so that slabs have pages of their own on every machine.  */
#define SMALL_PIECE_SHIFT 16
#define SMALL_PIECE (1UL << SMALL_PIECE_SHIFT)

/* How many of the bytes from START to END are in free blocks of slabs.  */
static size_t small_free_bytes (uintptr_t start, uintptr_t end);
static int heap_release (mstate av, uintptr_t lo, uintptr_t hi);

/* Bytes to skip in a free chunk at P to get to the start of a slab.  They have
   to be enough for a chunk of their own.  */
static __always_inline size_t
small_skip (mchunkptr p)
{
  size_t skip = -(uintptr_t) p % SMALL_PIECE;
  return skip == 0 || skip >= MINSIZE ? skip : skip + SMALL_PIECE;
}

/* The largest slab for which there is a place in the free chunk P.  */
static __always_inline unsigned int
line_pieces (mchunkptr p)
{
  INTERNAL_SIZE_T size = chunksize (p), skip = small_skip (p);
  return size < skip ? 0 : MIN ((size - skip) / SMALL_PIECE, UINT16_MAX);
}

/* Return true if the free chunk P is in a tree.  If the program has written
   to it, unlink_chunk finds that.  */
static __always_inline bool
line_has (mchunkptr p)
{
  return p->fd == p;
}

/* The first page of N that can be released.  */
static __always_inline uintptr_t
line_first_page (struct line_node *n)
{
  return ALIGN_UP ((uintptr_t) (n + 1), GLRO (dl_pagesize));
}

static __always_inline bool
line_node_dirty (struct line_node *n)
{
  return ALIGN_DOWN (n->released, GLRO (dl_pagesize)) > line_first_page (n);
}

/* Compute MAX, PIECES and DIRTY of N again.  Return true if one has
   changed.  */
static bool
line_pull (struct line_node *n)
{
  INTERNAL_SIZE_T max = chunksize (&n->chunk);
  unsigned int pieces = line_pieces (&n->chunk);
  bool dirty = line_node_dirty (n);
  for (int i = 0; i < 2; i++)
    if (n->child[i] != NULL)
      {
	max = MAX (max, n->child[i]->max);
	pieces = MAX (pieces, n->child[i]->pieces);
	dirty |= n->child[i]->dirty;
      }
  bool changed = max != n->max || pieces != n->pieces || dirty != n->dirty;
  n->max = max;
  n->pieces = pieces;
  n->dirty = dirty;
  return changed;
}

/* Abort if CHILD, which can be NULL, does not point back to PARENT.  The
   program can have written to memory that it has freed.  */
static __always_inline void
line_check (struct line_node *child, struct line_node *parent)
{
  if (child != NULL && __glibc_unlikely (child->parent != parent))
    malloc_printerr ("corrupted tree of free chunks");
}

/* The subtree at N has changed; N can be NULL.  */
static void
line_pull_up (struct line_node *n)
{
  while (n != NULL && line_pull (n))
    {
      struct line_node *parent = n->parent;
      if (parent != NULL && __glibc_unlikely (parent->child[0] != n
					      && parent->child[1] != n))
	malloc_printerr ("corrupted tree of free chunks");
      n = parent;
    }
}

/* Split the tree T into the chunks below ADDRESS and the others.  */
static void
line_split (struct line_node *t, uintptr_t address, struct line_node *parts[2])
{
  struct line_node **ends[2] = { &parts[0], &parts[1] };
  struct line_node *last[2] = { NULL, NULL };
  while (t != NULL)
    {
      int side = (uintptr_t) t >= address;
      *ends[side] = t;
      t->parent = last[side];
      last[side] = t;
      ends[side] = &t->child[!side];
      line_check (*ends[side], t);
      t = *ends[side];
    }
  for (int side = 0; side < 2; side++)
    {
      *ends[side] = NULL;
      for (t = last[side]; t != NULL; t = t->parent)
	line_pull (t);
    }
}

/* Join two trees, all chunks of LOW being below those of HIGH.  */
static struct line_node *
line_join (struct line_node *low, struct line_node *high)
{
  struct line_node *root, *last = NULL, **link = &root;
  while (low != NULL && high != NULL)
    {
      bool side = low->key < high->key;
      struct line_node *t = side ? high : low;
      *link = t;
      t->parent = last;
      last = t;
      link = &t->child[!side];
      line_check (*link, t);
      if (side)
	high = *link;
      else
	low = *link;
    }
  struct line_node *rest = low != NULL ? low : high;
  *link = rest;
  if (rest != NULL)
    rest->parent = last;
  for (; last != NULL; last = last->parent)
    line_pull (last);
  return root;
}

/* Move the line of AV to LINE.  */
static void
line_set (mstate av, uintptr_t line)
{
  struct line_node *parts[2];
  bool lower = line < av->line;
  line_split (av->line_root[!lower], line, parts);
  if (lower)
    {
      av->line_root[0] = parts[0];
      av->line_root[1] = line_join (parts[1], av->line_root[1]);
    }
  else
    {
      av->line_root[0] = line_join (av->line_root[0], parts[0]);
      av->line_root[1] = parts[1];
    }
  av->line = line;
}

/* Return where the trees of AV point to N.  */
static struct line_node **
line_link (mstate av, struct line_node *n)
{
  struct line_node *parent = n->parent;
  struct line_node **link = (parent == NULL ? &av->line_root[av->line_root[1] == n]
			     : &parent->child[parent->child[1] == n]);
  if (__glibc_unlikely (*link != n))
    malloc_printerr ("corrupted tree of free chunks");
  line_check (n->child[0], n);
  line_check (n->child[1], n);
  return link;
}

/* Put the free chunk P, with its head and foot set, into its tree.  Its
   pages from RELEASED on are released.  */
static void __attribute_noinline__
line_insert (mstate av, mchunkptr p, uintptr_t released)
{
  struct line_node *n = (struct line_node *) p;
  INTERNAL_SIZE_T size = chunksize (p);
  /* A key that looks random keeps the tree flat.
     TO LEARN: not possible.  Chunks start at multiples of 16, and the others
     are constants of a common hash function for 64 bits, the same on all
     machines.  */
  uint64_t key = (uintptr_t) p >> 4;
  key = (key ^ (key >> 32)) * 0xd6e8feb86659fd93;
  key = (key ^ (key >> 32)) * 0xd6e8feb86659fd93;

  p->fd = p->bk = p;
  p->fd_nextsize = NULL;
  n->released = MIN (released, (uintptr_t) p + size);
  av->line_released += (uintptr_t) p + size - n->released;
  n->key = key >> 32;
  av->line_free += size;
  av->line_count++;

  struct line_node **link = &av->line_root[(uintptr_t) p >= av->line];
  struct line_node *parent = NULL, *t;
  while ((t = *link) != NULL)
    {
      line_check (t, parent);
      if (t->key < n->key)
	break;
      parent = t;
      link = &t->child[n > t];
    }
  line_split (t, (uintptr_t) n, n->child);
  for (int i = 0; i < 2; i++)
    if (n->child[i] != NULL)
      n->child[i]->parent = n;
  *link = n;
  n->parent = parent;
  line_pull (n);
  line_pull_up (parent);
}

/* Chunk P leaves its tree.  */
static void __attribute_noinline__
line_remove (mstate av, mchunkptr p)
{
  struct line_node *n = (struct line_node *) p;
  struct line_node **link = line_link (av, n);
  struct line_node *t = line_join (n->child[0], n->child[1]);

  *link = t;
  if (t != NULL)
    t->parent = n->parent;
  line_pull_up (n->parent);

  av->line_free -= chunksize (p);
  av->line_released -= (uintptr_t) p + chunksize (p) - n->released;
  av->line_count--;
}

static inline void
line_note_unlink (mstate av, mchunkptr p)
{
  if (line_has (p))
    line_remove (av, p);
}

/* The start of chunk N has moved to TO, up because it was split or down
   because the memory before it was freed.  TO, now of SIZE bytes, takes the
   place of N in the tree.  The two can overlap.  */
static void
line_move (mstate av, struct line_node *n, mchunkptr to, INTERNAL_SIZE_T size)
{
  struct line_node *r = (struct line_node *) to;
  struct line_node **link = line_link (av, n);
  struct line_node old = *n;

  set_head (to, size | PREV_INUSE);
  set_foot (to, size);
  to->fd = to->bk = to;
  to->fd_nextsize = NULL;
  r->child[0] = old.child[0];
  r->child[1] = old.child[1];
  r->parent = old.parent;
  r->max = old.max;
  r->released = MAX (old.released, (uintptr_t) to);
  av->line_released -= r->released - old.released;
  r->key = old.key;
  r->pieces = old.pieces;
  r->dirty = old.dirty;
  *link = r;
  for (int i = 0; i < 2; i++)
    if (r->child[i] != NULL)
      r->child[i]->parent = r;
  av->line_free -= (uintptr_t) to - (uintptr_t) n;
  line_pull_up (r);
}

/* Chunk N in the tree has grown at its end by BYTES, and its head and foot
   are set.  Its pages from RELEASED on are released.  */
static void
line_grow (mstate av, struct line_node *n, INTERNAL_SIZE_T bytes,
	   uintptr_t released)
{
  uintptr_t end = (uintptr_t) n + chunksize (&n->chunk);
  av->line_released -= end - bytes - n->released;
  n->released = MIN (released, end);
  av->line_released += end - n->released;
  av->line_free += bytes;
  line_pull_up (n);
}

/* Return the lowest chunk with NB bytes or more.  There must be one.  */
static struct line_node *
line_find (mstate av, INTERNAL_SIZE_T nb)
{
  struct line_node *n = av->line_root[0];
  if (n == NULL || n->max < nb)
    n = av->line_root[1];
  for (;;)
    {
      if (n->child[0] != NULL && n->child[0]->max >= nb)
	n = n->child[0];
      else if (chunksize (&n->chunk) >= nb)
	return n;
      else
	n = n->child[1];
    }
}

/* Return the lowest chunk with a place for a slab of PIECES, or NULL.  */
static struct line_node *
line_find_slab (mstate av, unsigned int pieces)
{
  struct line_node *n = av->line_root[0];
  if (n == NULL || n->pieces < pieces)
    n = av->line_root[1];
  if (n == NULL || n->pieces < pieces)
    return NULL;
  for (;;)
    {
      if (n->child[0] != NULL && n->child[0]->pieces >= pieces)
	n = n->child[0];
      else if (line_pieces (&n->chunk) >= pieces)
	return n;
      else
	n = n->child[1];
    }
}

/* Return the highest dirty chunk below LIMIT in ROOT, or NULL.  */
static struct line_node *
line_dirty_before (struct line_node *root, uintptr_t limit)
{
  struct line_node *n = root, *parent = NULL, *candidate = NULL;
  struct line_node *candidate_parent = NULL;
  bool exact = false;
  while (n != NULL && n->dirty)
    {
      line_check (n, parent);
      parent = n;
      if ((uintptr_t) n >= limit)
        n = n->child[0];
      else
	{
          if (line_node_dirty (n))
            {
              candidate = n;
              exact = true;
            }
          else if (n->child[0] != NULL && n->child[0]->dirty)
            {
              candidate = n->child[0];
              candidate_parent = n;
              exact = false;
            }
          n = n->child[1];
	}
    }
  n = candidate;
  parent = candidate_parent;
  if (!exact)
    while (n != NULL)
      {
        line_check (n, parent);
        parent = n;
        if (n->child[1] != NULL && n->child[1]->dirty)
          n = n->child[1];
        else if (line_node_dirty (n))
          break;
        else
          n = n->child[0];
      }
  if (n != NULL && n->released > (uintptr_t) n + chunksize (&n->chunk))
    malloc_printerr ("corrupted tree of free chunks");
  return n;
}

/* A failed highest chunk must not starve the lower chunks.  Finish that
   pass before returning to the top; returning NULL once also lets a cost
   probe try the top chunk instead of the same failed range again.  */
static struct line_node *
line_find_dirty (mstate av)
{
  uintptr_t limit = av->line_retry_before != 0
                    ? av->line_retry_before : UINTPTR_MAX;
  struct line_node *n = line_dirty_before (av->line_root[1], limit);
  if (n == NULL)
    n = line_dirty_before (av->line_root[0], limit);
  if (n == NULL)
    av->line_retry_before = 0;
  return n;
}

/* Return the lowest chunk of the tree T, or NULL.  */
static struct line_node *
line_lowest (struct line_node *t)
{
  while (t != NULL && t->child[0] != NULL)
    t = t->child[0];
  return t;
}

/* Return the chunk after N by address, or the lowest one if N is NULL.  */
static struct line_node *
line_successor (mstate av, struct line_node *n)
{
  if (n == NULL)
    return line_lowest (av->line_root[av->line_root[0] == NULL]);
  if (n->child[1] != NULL)
    return line_lowest (n->child[1]);
  while (n->parent != NULL && n->parent->child[1] == n)
    n = n->parent;
  if (n->parent != NULL)
    return n->parent;
  return n == av->line_root[0] ? line_lowest (av->line_root[1]) : NULL;
}

static bool trim_clock (uint64_t *now);
static bool trim_now (uint64_t *now);
static void line_use_cut (mstate av, mchunkptr p);
static bool line_can_trim_top (mstate av);
static bool line_trim_top (mstate av, INTERNAL_SIZE_T resident,
			   INTERNAL_SIZE_T keep, uintptr_t floor);

/* Return the free chunk of TRIM_MIN_SIZE bytes or more that is in no tree,
   or NULL.  There is at most one, which line_take has left in the unsorted
   bin, and it is the oldest there.  */
static mchunkptr
line_outside (mstate av)
{
  mchunkptr p = last (unsorted_chunks (av));
  return (p != unsorted_chunks (av) && chunksize (p) >= TRIM_MIN_SIZE
	  ? p : NULL);
}

/* Bytes released in free chunks.  */
static INTERNAL_SIZE_T
line_absent (mstate av)
{
  INTERNAL_SIZE_T bytes = av->line_released;
  mchunkptr p = line_outside (av);
  if (p != NULL)
    {
      uintptr_t end = (uintptr_t) p + chunksize (p);
      bytes += end - MIN (MAX (av->line_rest, (uintptr_t) p), end);
    }
  return bytes;
}

/* Bytes outside the top chunk that are not released.  */
static INTERNAL_SIZE_T
line_resident (mstate av)
{
  return av->system_mem - chunksize (av->top) - line_absent (av);
}

/* The time in ms for which uses are remembered.  Memory needed again
   within it was released too early.
   TO LEARN: an estimate, not measured.  A program whose use goes up less
   often than this has to get the memory back each time until line_gaps has
   learned when.  The same on all machines, since it depends on the program.
   From: line_gaps, the times after which memory was needed again.  */
#define LINE_INTERVAL 60000

/* What is released or taken back at once, and differences that do not matter.
   TO LEARN: the size of a huge page if pages have 4 KiB, so that no huge page
   is split.  With pages of 16 or 64 KiB, huge pages have 32 or 512 MiB, and
   this is only a small step.  From: line_costs, how much can be released in
   the time that a free may take.  */
#define LINE_STEP (2UL << 20)

/* The part of N from LO on that the next step releases starts here.  */
static uintptr_t
line_step (uintptr_t lo, uintptr_t hi)
{
  return hi - lo > LINE_STEP ? ALIGN_DOWN (hi - 1, LINE_STEP) : lo;
}

/* Pages of N before HI are to be released.  A huge page that was used before HI
   can have brought back memory after it.  Return where to stop.  */
static uintptr_t
line_huge_end (struct line_node *n, uintptr_t hi)
{
  INTERNAL_SIZE_T size = chunksize (&n->chunk);
  /* What is after the chunk is in use.  */
  if (__glibc_unlikely (size != prev_size (chunk_at_offset (&n->chunk, size))))
    malloc_printerr ("corrupted size vs. prev_size");
  return MIN (ALIGN_UP (hi, LINE_STEP),
	      ALIGN_DOWN ((uintptr_t) n + size, GLRO (dl_pagesize)));
}

/* What a release costs is the CPU time of this thread.  On a busy machine, much
   more time can pass while the thread does not run.  In ns.  */
struct line_time
{
  uint64_t passed, cpu;
};

static uint64_t
line_cpu (void)
{
  struct timespec ts;
  int err = errno;
  if (__clock_gettime (CLOCK_THREAD_CPUTIME_ID, &ts) == 0)
    return (uint64_t) ts.tv_sec * 1000000000 + ts.tv_nsec;
  __set_errno (err);
  return 0;
}

/* Return true if AV can spend time again, and store when it begins.  */
static bool
line_begin (mstate av, struct line_time *begin)
{
  if (!trim_clock (&begin->passed) || begin->passed < av->line_next)
    return false;
  begin->cpu = line_cpu ();
  return true;
}

/* AV has spent time since BEGIN: wait until it is within the budget again, but
   not longer than uses are remembered.  Return the time, or 0 if it is not
   known.  */
static uint64_t
line_pay (mstate av, const struct line_time *begin)
{
  struct line_time end = { .cpu = line_cpu () };
  if (!trim_clock (&end.passed))
    return 0;
  uint64_t spent = end.passed - begin->passed;
  /* Where the CPU time is only counted in large steps, it can be 0, or more
     than what has passed.  */
  if (end.cpu > begin->cpu)
    spent = MIN (spent, end.cpu - begin->cpu);
  /* The arena was locked for all of the time.  */
  uint64_t wait = (end.passed - begin->passed) * 1000 / mp_.trim_overhead;
  av->line_next = end.passed + MIN (wait, (uint64_t) LINE_INTERVAL * 1000000);
  return spent;
}

/* Measure what it costs to release memory and to get it back, with the
   chunk that would be released first, or the top chunk if there is none.
   Return false if it is too early for that or not possible.  */
static bool
line_measure (mstate av)
{
  const size_t ps = GLRO (dl_pagesize);
  struct line_node *n = line_find_dirty (av);
  struct line_time begin;
  uintptr_t lo, hi;
  if (n != NULL)
    {
      lo = line_first_page (n);
      hi = ALIGN_DOWN (n->released, ps);
    }
  else if (line_can_trim_top (av))
    {
      /* As much as TOP_PAD stays and might never have been used.  */
      lo = ALIGN_UP ((uintptr_t) av->top + MINSIZE
		     + MIN (mp_.top_pad, chunksize (av->top)), ps);
      hi = ALIGN_DOWN ((uintptr_t) av->top + chunksize (av->top), ps);
    }
  else
    return false;
  if (lo >= hi || !line_begin (av, &begin))
    return false;
  lo = line_step (lo, hi);
  if (heap_release (av, lo, hi) != 0)
    {
      if (n != NULL)
        av->line_retry_before = (uintptr_t) n;
      line_pay (av, &begin);
      return false;
    }
  /* A retry pass must move on after a successful probe too.  Otherwise
     newly freed low chunks can keep it from reaching the failed high
     chunk again.  The probe leaves its chunk dirty by touching it.  */
  if (n != NULL && av->line_retry_before != 0)
    av->line_retry_before = (uintptr_t) n;
  for (uintptr_t page = lo; page < hi; page += ps)
    *(volatile char *) page = 0;
  uint64_t spent = line_pay (av, &begin);
  if (spent == 0)
    return false;
  av->line_costs[av->line_cost_count++ % 3] = spent * 1024 / ((hi - lo) / ps);
  return true;
}

/* The median of the last measurements: a single one can include an interrupt,
   or time in which this thread did not run if the CPU time is not known.  */
static uint64_t
line_cost (mstate av)
{
  uint64_t a = av->line_costs[0], b = av->line_costs[1], c = av->line_costs[2];
  return MAX (MIN (a, b), MIN (MAX (a, b), c));
}

/* Return true if memory idle for IDLE ms can be released, now that USED
   bytes are in use.  All memory beyond that could be released and needed
   again at once: the time that takes has to be within the budget for the
   time the memory has been idle.  What the top chunk has lost counts as long
   as its use is remembered.  */
static bool
line_waited (mstate av, INTERNAL_SIZE_T used, uint64_t idle)
{
  INTERNAL_SIZE_T resident = line_resident (av);
  if (line_can_trim_top (av))
    resident += chunksize (av->top);
  uint64_t bytes = line_absent (av);
  if (resident > used)
    bytes += resident - used;
  bytes = MAX (bytes, av->line_uses[0].used - used) + LINE_STEP;
  double cost = ((double) (bytes / GLRO (dl_pagesize)) * line_cost (av)
		 / 1024);
  return idle * 1e6 * mp_.trim_overhead >= cost * 1000;
}

/* Return true if it is about time for the memory in use before to be needed
   again, judging by the last times that happened.  Getting it back within
   the budget takes a while, so that this starts early.  It is not kept for
   longer than after a use.  */
static bool
line_expected (mstate av, uint64_t now)
{
  unsigned int count = MIN (av->line_gap_count, 3);
  if (count == 0 || av->line_cost_count < 3
      || av->line_back <= 2 * av->line_low)
    return false;
  uint64_t least = av->line_gaps[0], most = least;
  for (unsigned int i = 1; i < count; i++)
    {
      least = MIN (least, av->line_gaps[i]);
      most = MAX (most, av->line_gaps[i]);
    }
  double lead = ((double) ((av->line_back - av->line_low)
			   / GLRO (dl_pagesize))
		 * line_cost (av) / 1024 * 1000 / mp_.trim_overhead / 1e6);
  double idle = now - av->line_back_time;
  return (idle + lead >= least
	  && idle <= MIN (most + lead, least + LINE_INTERVAL));
}

/* Return the lowest chunk that ends after ADDRESS, or NULL.  Chunks grow
   down when memory before them is freed, so that their start can move.  */
static struct line_node *
line_from (mstate av, uintptr_t address)
{
  struct line_node *found = NULL;
  for (int i = 0; i < 2 && found == NULL; i++)
    for (struct line_node *n = av->line_root[i]; n != NULL; )
      if ((uintptr_t) n + chunksize (&n->chunk) > address)
	{
	  found = n;
	  n = n->child[0];
	}
      else
	n = n->child[1];
  return found;
}

/* The last thread of AV ends.  Release the top chunk and the other free chunks
   if it is worth a call: a slab that small.c keeps can be after them.  But if
   that happened a short time ago too, the next thread will need the memory
   again.  small_release_ended does the rest later.  */
static void
line_last_thread (mstate av)
{
  int err = errno;
  uint64_t now, before = av->line_ended;
  if (!trim_now (&now))
    return;
  av->line_ended = now;
  if (before != 0 && now - before < LINE_INTERVAL)
    return;
  trim_top (av);
  mchunkptr p = line_outside (av);
  if (p != NULL)
    {
      line_use_cut (av, p);
      unlink_chunk (av, p);
      line_insert (av, p, MAX (av->line_rest, (uintptr_t) p));
    }
  struct line_node *n = NULL;
  while ((n = line_successor (av, n)) != NULL)
    {
      if (n->released > (uintptr_t) n + chunksize (&n->chunk))
	malloc_printerr ("corrupted tree of free chunks");
      uintptr_t lo = line_first_page (n);
      uintptr_t hi = ALIGN_DOWN (n->released, GLRO (dl_pagesize));
      if (hi < lo + LINE_STEP)
	continue;
      hi = line_huge_end (n, hi);
      if (heap_release (av, lo, hi) == 0)
        {
          av->line_released += n->released - lo;
          n->released = lo;
          line_pull_up (n);
        }
      else
        av->line_retry_before = (uintptr_t) n;
    }
  __set_errno (err);
}

#ifndef MADV_POPULATE_WRITE
# define MADV_POPULATE_WRITE 23
#endif

/* Get back the lowest released pages at LINE_READY or above, at most 2 MiB
   at a time.  */
static void
line_prepare (mstate av)
{
  const size_t ps = GLRO (dl_pagesize);
  struct line_node *n = line_from (av, av->line_ready);
  struct line_time begin;
  for (int i = 0; n != NULL; i++)
    {
      uintptr_t stop = (uintptr_t) n + chunksize (&n->chunk);
      uintptr_t hi = ALIGN_DOWN (stop, ps);
      uintptr_t lo = ALIGN_UP (n->released, ps);
      if (lo < hi)
	{
	  if (!line_begin (av, &begin))
	    return;
	  if (chunksize (&n->chunk) != prev_size (next_chunk (&n->chunk)))
	    malloc_printerr ("corrupted size vs. prev_size");
	  if (hi - lo > LINE_STEP)
	    stop = hi = lo + LINE_STEP;
	  if (__madvise ((void *) lo, hi - lo, MADV_POPULATE_WRITE) != 0)
	    {
	      line_pay (av, &begin);
	      av->line_back = 0;
	      return;
	    }
	  av->line_released -= stop - n->released;
	  n->released = stop;
	  line_pull_up (n);
	  line_pay (av, &begin);
	  return;
	}
      if (i == LINE_USES)
	return;
      av->line_ready = stop;
      n = line_successor (av, n);
    }
}

static void __attribute_noinline__
line_after_free (mstate av)
{
  uint64_t now;
  struct line_time begin;
  int err = errno;

  /* Read the clock less often while it does not advance.  */
  if (!trim_now (&now))
    return;
  av->line_skip_next = (now == av->line_clock
			? MIN (2 * av->line_skip_next + 1, TRIM_SKIP_MAX) : 0);
  av->line_skip = av->line_skip_next;
  atomic_store_relaxed (&av->line_clock, now);

  /* Record the use since the last call.  Less than a huge page makes no
     difference.  */
  INTERNAL_SIZE_T used = av->line_peak;
  uintptr_t high = av->line_high;
  uintptr_t top = av->line_top;
  uint64_t high_time = now, top_time = now;
  int count = av->line_use_count;
  if (count > 0 && used > av->line_keep
      && av->line_uses[0].used > av->line_keep)
    {
      av->line_again = MAX (av->line_again, used);
      /* Many calls can see the same mistake.  */
      if (now >= av->line_trust)
	{
	  /* TO LEARN: the factor 2 is an estimate.  How long it is kept is
	     learned with it: longer after each mistake.  */
	  av->line_doubt = MAX (2 * av->line_doubt, LINE_INTERVAL);
	  av->line_trust = now + av->line_doubt;
	}
    }
  /* The memory in use before is needed again once the use is closer to that
     than to what was kept, in proportion.  If it is ready, it counts as
     used, so that it stays.  Small changes of the use teach nothing.
     TO LEARN: that is less than a factor of 2, here and in line_expected.  An
     estimate, and the same on all machines, since it depends on the program.
     From: whether the memory was needed again at the time expected.  */
  if (av->line_back != 0
      && ((double) used * used
	  > (double) av->line_back * MAX (av->line_low, LINE_STEP)))
    {
      if (av->line_back > 2 * av->line_low)
	av->line_gaps[av->line_gap_count++ % 3] = now - av->line_back_time;
      if (av->line_keep >= av->line_back)
	used = MAX (used, av->line_back);
      av->line_back = 0;
    }
  while (count > 0 && av->line_uses[count - 1].used < used + LINE_STEP)
    {
      count--;
      used = MAX (used, av->line_uses[count].used);
      /* Without the times, a use that stays the same would never forget
	 them.  */
      if (av->line_uses[count].high > high
	  && now - av->line_uses[count].high_time < LINE_INTERVAL)
	{
	  high = av->line_uses[count].high;
	  high_time = av->line_uses[count].high_time;
	}
      if (av->line_uses[count].top > top
	  && now - av->line_uses[count].top_time < LINE_INTERVAL)
	{
	  top = av->line_uses[count].top;
	  top_time = av->line_uses[count].top_time;
	}
    }
  if (count == LINE_USES)
    {
      /* Join the two closest: the larger use at the later time.  */
      int i = 1;
      for (int j = 2; j < count; j++)
	if (av->line_uses[j - 1].used - av->line_uses[j].used
	    < av->line_uses[i - 1].used - av->line_uses[i].used)
	  i = j;
      av->line_uses[i].used = av->line_uses[i - 1].used;
      if (av->line_uses[i - 1].high > av->line_uses[i].high)
	{
	  av->line_uses[i].high = av->line_uses[i - 1].high;
	  av->line_uses[i].high_time = av->line_uses[i - 1].high_time;
	}
      if (av->line_uses[i - 1].top > av->line_uses[i].top)
	{
	  av->line_uses[i].top = av->line_uses[i - 1].top;
	  av->line_uses[i].top_time = av->line_uses[i - 1].top_time;
	}
      count--;
      memmove (av->line_uses + i - 1, av->line_uses + i,
	       (count - i + 1) * sizeof av->line_uses[0]);
    }
  av->line_uses[count].used = used;
  av->line_uses[count].high = high;
  av->line_uses[count].high_time = high_time;
  av->line_uses[count].top = top;
  av->line_uses[count].top_time = top_time;
  av->line_uses[count].time = now;
  av->line_use_count = ++count;
  av->line_peak = 0;
  av->line_high = 0;
  av->line_top = 0;

  bool expected = line_expected (av, now);

  /* Skip the largest uses that were long enough ago, but keep what was
     needed again before, and what is beyond all uses known to end for
     long.  Measure again before keeping less, but at first only if there is
     something to release: less cannot be kept before a use was long ago.  */
  int old;
  INTERNAL_SIZE_T keep;
  bool measured = false;
  used = av->line_uses[count - 1].used;
  for (;;)
    {
      old = 0;
      if (av->line_cost_count >= 3)
	while (old + 1 < count
	       && line_waited (av, used, now - av->line_uses[old].time))
	  old++;
      keep = MAX (av->line_uses[old].used,
		  MIN (av->line_again, av->line_uses[0].used));
      if (av->line_uses[0].used > av->line_idle)
	keep = MIN (keep + av->line_uses[0].used - av->line_idle,
		    av->line_uses[0].used);
      if (expected)
	keep = MAX (keep, av->line_back);
      if (measured || (av->line_cost_count >= 3
		       ? keep >= av->line_keep : count == 1)
	  || (av->line_idle == 0
	      && now - av->line_uses[0].time < LINE_INTERVAL
	      && (line_resident (av) + chunksize (av->top)
		  < keep + LINE_STEP)))
	break;
      measured = line_measure (av);
      if (!measured)
	break;
    }
  if (!measured && keep < av->line_keep)
    {
      old = 0;
      keep = av->line_keep;
    }
  if (keep < av->line_keep && av->line_back == 0)
    {
      av->line_back = av->line_keep;
      av->line_back_time = av->line_uses[0].time;
      av->line_low = keep;
    }
  av->line_low = MIN (av->line_low, keep);
  if (!expected)
    av->line_ready = 0;
  av->line_keep = keep;

  high = top = 0;
  for (int i = 0; i < count; i++)
    {
      if (i >= old)
	high = MAX (high, av->line_uses[i].high);
      /* KEEP can be for a use that was skipped, and as above less than a
	 huge page makes no difference.  */
      if (av->line_uses[i].used < keep + LINE_STEP)
	top = MAX (top, av->line_uses[i].top);
    }
  high = ALIGN_UP (high, LINE_STEP);
  if (high < av->line)
    line_set (av, high);

  /* Forget them later.  */
  int forget = 0;
  while (forget < old
	 && now - av->line_uses[forget].time >= LINE_INTERVAL)
    forget++;
  if (forget > 0)
    {
      av->line_idle = MAX (av->line_idle, av->line_uses[0].used);
      if (av->line_back == 0)
	{
	  av->line_back = av->line_low = keep;
	  av->line_back_time = av->line_uses[0].time;
	}
      count -= forget;
      memmove (av->line_uses, av->line_uses + forget,
	       count * sizeof av->line_uses[0]);
      av->line_use_count = count;
      if (now >= av->line_trust)
	av->line_again = MIN (av->line_again, av->line_uses[0].used);
    }

  /* Release what is beyond that, the end of the top chunk first.  */
  INTERNAL_SIZE_T resident = line_resident (av);
  bool trimmed = line_trim_top (av, resident, keep, top);
  struct line_node *n = trimmed ? NULL : line_find_dirty (av);
  if (n != NULL && resident > keep)
    {
      uintptr_t lo = MAX (line_first_page (n), av->line);
      uintptr_t hi = ALIGN_DOWN (n->released, GLRO (dl_pagesize));
      if (hi > lo)
	lo = line_step (lo, hi);
      /* A retry pass can reach a chunk below the working boundary, or
         one whose step would cross the retained amount.  Advance past
         it too, so that the next pass can retry the failed high chunk.
         It can be eligible again on a later pass.  A call that only
         waits for its budget keeps its position.  */
      if (av->line_retry_before != 0
          && (hi <= lo || hi - lo > resident - keep))
        av->line_retry_before = (uintptr_t) n;
      if (hi > lo && hi - lo <= resident - keep
	  && line_begin (av, &begin))
	{
	  hi = line_huge_end (n, hi);
          if (heap_release (av, lo, hi) == 0)
            {
              av->line_released += n->released - lo;
              n->released = lo;
              line_pull_up (n);
              if (av->line_retry_before != 0)
                av->line_retry_before = (uintptr_t) n;
            }
          else
            av->line_retry_before = (uintptr_t) n;
	  line_pay (av, &begin);
	}
    }
  else if (!trimmed && expected && av->line_released != 0
	   && resident + chunksize (av->top) < keep)
    line_prepare (av);
  __set_errno (err);
}

/* Store the time of CLOCK_MONOTONIC in *NOW, in nanoseconds.  Return
   false, and leave errno unchanged, if the clock cannot be read.  */
static bool
trim_clock (uint64_t *now)
{
  struct timespec ts;
  int err = errno;

  if (__clock_gettime (CLOCK_MONOTONIC, &ts) != 0)
    {
      __set_errno (err);
      return false;
    }
  *now = (uint64_t) ts.tv_sec * 1000000000 + ts.tv_nsec;
  return true;
}

/* Store the time in milliseconds in *NOW.  This uses
   CLOCK_MONOTONIC_COARSE where the system has it, which is cheaper to
   read than CLOCK_MONOTONIC and as precise as needed for how long memory
   stays free, and CLOCK_MONOTONIC otherwise.  Return false, and leave
   errno unchanged, if the time cannot be read.  */
static bool
trim_now (uint64_t *now)
{
  struct timespec ts;
  int err = errno;

#ifdef CLOCK_MONOTONIC_COARSE
  static int no_coarse_clock;
  if (!atomic_load_relaxed (&no_coarse_clock))
    {
      if (__clock_gettime (CLOCK_MONOTONIC_COARSE, &ts) == 0)
	{
	  *now = (uint64_t) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
	  return true;
	}
      atomic_store_relaxed (&no_coarse_clock, 1);
    }
#endif
  bool ok = __clock_gettime (CLOCK_MONOTONIC, &ts) == 0;
  __set_errno (err);
  if (ok)
    *now = (uint64_t) ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
  return ok;
}

static void
trim_record_set (mchunkptr p, uint64_t time, bool released)
{
  struct trim_record *r = trim_record_at (p);

  r->time = (time << 2) | (released ? TRIM_RELEASED : 0);
  r->check = r->time ^ (uintptr_t) p;
}

/* An unfinished scan, with at least one whole page still in front.  */
static inline void
trim_record_progress (mchunkptr p, uint64_t time, size_t pages, bool retry)
{
  struct trim_record *r = trim_record_at (p);
  trim_progress_pages (p) = pages;
  r->time = (time << 2) | (retry ? TRIM_RETRY : TRIM_PARTIAL);
  r->check = r->time ^ (uintptr_t) p;
}

/* Read the record of free chunk P.  Return false if it has none.  */
static bool
trim_record_get (mchunkptr p, uint64_t *time, bool *released)
{
  struct trim_record *r = trim_record_at (p);

  if ((r->time ^ (uintptr_t) p) != r->check)
    return false;
  *time = r->time >> 2;
  *released = (r->time & TRIM_FLAGS) == TRIM_RELEASED;
  return true;
}

/* Make sure that free chunk P is not taken to have a record.  */
static void
trim_record_clear (mchunkptr p)
{
  struct trim_record *r = trim_record_at (p);

  r->time = 0;
  r->check = ~(uint64_t) (uintptr_t) p;
}

/* Write a new record into free chunk P, which became free just now.
   Return the time in *NOW, or false if it cannot be read, in which case
   P is not taken to have a record.  */
static bool
trim_record_new (mchunkptr p, uint64_t *now)
{
  if (!trim_now (now))
    {
      trim_record_clear (p);
      return false;
    }
  trim_record_set (p, *now, false);
  return true;
}

/* Record the intersection of the released suffix [POS, END) with the
   complete pages of P after a split or a forward merge.  */
static void
trim_save_suffix (mchunkptr p, uint64_t freed, uintptr_t pos, uintptr_t end)
{
  size_t ps = GLRO (dl_pagesize);
  uintptr_t first = ALIGN_UP ((uintptr_t) p + TRIM_KEEP, ps);
  if (first < pos && pos < end)
    trim_record_progress (p, freed, (end - pos) / ps, false);
  else
    trim_record_set (p, freed, first < end && pos <= first);
}

/* Chunk P of SIZE bytes in arena AV has just become free.  It was
   merged with the free chunk of BACK bytes before it and with the free
   chunk NEXT of FWD bytes after it, where BACK and FWD are 0 if not.

   If the larger of these chunks has a record and is at least as large
   as the memory just freed, P keeps its record instead of reading the
   clock for a new one.  Taking the record of the largest part keeps a
   small chunk that has been free for long from making a large chunk
   that was freed just now look idle.  A chunk does not look new each
   time memory next to it is freed, which would prevent release while
   the program allocates and frees at its edge, and freeing next to a
   free chunk, as when a program frees many blocks in a row, costs no
   more than a few loads.  The memory just freed then counts as free
   for as long as that chunk, so it can be released before it has stayed
   unused for the delay; if it is used again, its faults are counted and
   the delay grows.  A record inherited from NEXT keeps the pages
   already released at its end, even when that was all of NEXT.
   Extending a chunk at the high end makes its old suffix an
   interior range, so start over to include the newly freed pages.

   trim_note_free is inlined and only checks whether P keeps its record
   as it is, the common case; trim_record_free does the rest.  */
static void __attribute_noinline__
trim_record_free (mstate av, mchunkptr p, INTERNAL_SIZE_T own,
		  INTERNAL_SIZE_T back, mchunkptr next, INTERNAL_SIZE_T fwd)
{
  uint64_t freed;
  bool released;
  uint64_t now;

  /* A free chunk whose pages were released and that memory is freed
     next to again is in use: the program allocates from it and frees
     into it.  Keeping its old time would make it look idle for longer
     and longer, so that it would be released again and again, whatever
     the delay, and every allocation from it would fault.  Restart the
     delay when clearing a fully released record.  A forward merge
     can keep that record as described below.  */
  if (back >= TRIM_MIN_SIZE && back >= own && back >= fwd)
    {
      if (trim_record_get (p, &freed, &released))
	{
	  if (released && trim_now (&now))
	    freed = now;
	  trim_record_set (p, freed, false);
	}
      return;
    }
  if (fwd >= TRIM_MIN_SIZE && fwd >= own)
    {
      if (trim_record_get (next, &freed, &released))
	{
	  if (released
	      || (trim_record_at (next)->time & TRIM_FLAGS) == TRIM_PARTIAL)
	    {
	      size_t ps = GLRO (dl_pagesize);
	      uintptr_t first = ALIGN_UP ((uintptr_t) next + TRIM_KEEP, ps);
	      uintptr_t end = ALIGN_DOWN ((uintptr_t) next + fwd, ps);
	      uintptr_t pos = first;
	      if (!released)
		pos = trim_scan_position (next, first, end, ps);
	      /* Restart the delay only when adding complete pages
		 before a fully released chunk.  A smaller free does
		 not need a clock reading or a new release.  */
	      if (released && ALIGN_UP ((uintptr_t) p + TRIM_KEEP, ps) < first
		  && trim_now (&now))
		{
		  av->trim_free_time = now;
		  freed = now;
		}
	      trim_save_suffix (p, freed, pos, end);
	      return;
	    }
	  trim_record_set (p, freed, false);
	}
      else
	trim_record_clear (p);
      return;
    }
  if (trim_record_new (p, &now))
    av->trim_free_time = now;
}

static __always_inline void
trim_note_free (mstate av, mchunkptr p, INTERNAL_SIZE_T size,
		INTERNAL_SIZE_T back, mchunkptr next, INTERNAL_SIZE_T fwd)
{
  INTERNAL_SIZE_T own = size - back - fwd;

  /* Extending a chunk invalidates its release state or retry position.  */
  if (back >= TRIM_MIN_SIZE && back >= own && back >= fwd
      && (trim_record_at (p)->time & TRIM_FLAGS) == 0)
    return;
  trim_record_free (av, p, own, back, next, fwd);
}

/* Return whether free chunk P of arena AV, which contains the free chunk
   of MERGED_BACK bytes before the BEFORE - MERGED_BACK bytes just freed
   and the SIZE - BEFORE bytes of the free chunk after them, keeps its
   record as it is, see trim_note_free.  This is the common
   case when a program frees many blocks in a row next to a free chunk,
   and is checked inline in _int_free_merge_chunk so that it costs no
   call.  */
static __always_inline bool
trim_keeps_record (mstate av, mchunkptr p, INTERNAL_SIZE_T size,
		   INTERNAL_SIZE_T merged_back, INTERNAL_SIZE_T before)
{
  return (p != av->top && merged_back >= TRIM_MIN_SIZE
	  && merged_back >= before - merged_back
	  && merged_back >= size - before
	  && (trim_record_at (p)->time & TRIM_FLAGS) == 0);
}

/* A free of a chunk of TRIM_MIN_SIZE bytes or more in arena AV has gone
   through _int_free_maybe_trim.  Call trim_after_free when it has
   something to do, and otherwise only count down trim_skip, see
   trim_release_idle.  This is done by the callers of
   _int_free_maybe_trim, which already know that the release is enabled,
   so that _int_free_maybe_trim does not check it again.  trim_skip is
   counted down first, so that a range of released pages in the top
   chunk does not keep it from reaching 0.  */
static __always_inline void
trim_check_release (mstate av)
{
  if (--av->trim_skip <= 0 || av->trim_free_time != 0
      || av->trim_top_end != 0)
    trim_after_free (av);
}

/* Measure the time to fault in a released page in arena AV, at time NOW
   in milliseconds, on the released pages from FROM to TO of a chunk
   VICTIM that is being allocated.  The first byte of up to
   TRIM_FAULT_PAGES pages that start before TO is written.  These
   pages will serve the allocation or hold the new free record.  This
   also measures allocations smaller than a page as malloc takes them
   one after another from a free chunk.  The allocation has not yet
   been returned to the program.

   Nothing is written in the chunk header of VICTIM, whose first word
   belongs to the previous chunk.  On a split, trim_note_alloc may
   include a page that will hold the record of the remainder.  The
   remainder is still free storage at this point.  Its header, links
   and record are written after sampling.  A sample normally accounts
   for a quarter of the estimate.  The first sample and a sample after
   a trial are handled below.

   Each page is timed on its own, and the measurement is the median.
   The first faults after the program has been idle can cost several
   times more than the ones after them, and a mean over a few pages
   would charge that to every page that is used again: in a program that
   used 30 MB again after 1.5 s idle, the mean of 30 pages was 2.5 to
   3.2 us, while the whole reuse cost about 1.1 us per page, so that a
   budget that could pay for the release seemed too small.  The median
   was about 1.8 us; see trim_should_sample for the rest of the
   difference.  The two readings of the clock per page cost about a
   microsecond in all, once a window.  */
static void
trim_sample_fault (mstate av, mchunkptr victim, uintptr_t from,
		   uintptr_t to, uint64_t now)
{
  const size_t ps = GLRO (dl_pagesize);
  uintptr_t page = ALIGN_UP (MAX (from, (uintptr_t) victim + CHUNK_HDR_SZ),
			     ps);

  if (page >= to)
    return;
  size_t n = MIN ((to - page + ps - 1) / ps, TRIM_FAULT_PAGES);

  uint64_t times[TRIM_FAULT_PAGES];
  for (size_t j = 0; j < n; j++)
    {
      uint64_t start, end_time;
      if (!trim_clock (&start))
	return;
      *(volatile char *) (page + j * ps) = 0;
      if (!trim_clock (&end_time) || end_time < start)
	return;
      /* Keep TIMES sorted.  */
      uint64_t d = end_time - start;
      size_t k = j;
      for (; k > 0 && times[k - 1] > d; k--)
	times[k] = times[k - 1];
      times[k] = d;
    }
  uint64_t cost = MIN (times[n / 2], UINT32_MAX);
  cost = MAX (cost, 1);

  /* The first measurement replaces the estimate of trim_measure_fault,
     whatever N is.  If the program takes many small pieces before
     writing to any, the piece that reaches TRIM_SAMPLE_AFTER may be
     measured on one page that is the first fault after idle, several
     times the usual cost.  This can keep memory resident longer
     than necessary.  Subsequent measurements normally move the
     estimate a quarter of the way toward the measured cost of
     reusing these pages.

     After a trial release, replace the stale estimate if at least half
     a sample is available.  A short sample may be dominated by a few
     slow faults after a pause, so keep smoothing it as before.  */
  if (av->trim_last_sample == 0
      || (av->trim_trial_pages != 0 && n * 2 >= TRIM_FAULT_PAGES))
    av->trim_fault_cost = cost;
  else
    av->trim_fault_cost = (3 * (uint64_t) av->trim_fault_cost + cost) / 4;
  av->trim_trial = false;
  av->trim_trial_pages = 0;
  av->trim_last_sample = now;
  av->trim_next_sample = 2 * av->trim_since_sample;
}

/* Count PAGES released pages of arena AV that one allocation uses again
   at time NOW, and say whether to measure their faults: the number of
   those pages to skip before the measured ones, or UINT32_MAX for no
   measurement.  A reuse is a run of such allocations without a gap of
   a window.  Within one, the faults are measured once TRIM_SAMPLE_AFTER
   released pages have been used again, from the page of the allocation
   that reaches that count, so that the first pages of a reuse are not
   measured, and then each time the count of the reuse has doubled, so
   that a long reuse is measured a few times, mostly well after its
   start.  If fewer than TRIM_FAULT_PAGES pages of the allocation are
   left from there, the measured pages end at its end instead, so that
   the median is still taken over that many pages where the allocation
   has them.  A reuse that goes on for longer than a window is measured at
   least once per window as well.  Counting the pages of the allocation
   before the choice lets a reuse that is one large allocation be
   measured too: counted after it, such a reuse would never reach the
   count, as the next one starts again from 0.

   The first faults of a reuse, after the program has been idle, are
   much slower than the ones that follow.  In a program that used 30 MB
   again after 1.5 s idle, in a Linux VM, they took about 1.8 to 2.6 us,
   while a page fault took about 0.26 us in a loop; measured only there,
   the estimate came out at about 1.9 us, the cost of that reuse sat
   near the budget of 1%, and from round to round the arena kept 1 to
   88% of the memory while idle.  With the measurements spread over the
   reuse, the estimate fell to 1.1 to 1.5 us and the arena released the
   memory in each of 6 runs.  A reuse that is one allocation is still
   measured in its first faults, since malloc measures before the
   program writes to the rest.  The median of a few of them is close to
   the cost of the whole reuse: a program that used 1 MB again in one
   allocation after 1.5 s idle took about 2.0 us per page to write to
   it all, and the estimate was 1.5 to 2.1 us.  The very first fault is
   not: measured alone, in a reuse of 128 pages, it gave 7 to 8 us,
   which is why the measured pages are moved back from the end of the
   allocation.  An arena that uses fewer released pages again than
   TRIM_SAMPLE_AFTER in each reuse is not measured, and keeps the
   estimate of trim_measure_fault; its faults cost little.  With pages
   of 16 or 64 KiB this includes a reuse of 1 MB, of 64 or 16 pages:
   at most 127 faults per window, far below the budget.  Counting such
   reuses together would measure them, but then the allocation that
   reaches the count is often a small one at the start of a reuse,
   whose few pages are the first faults after the program was idle, and
   which would replace the estimate with several times the cost; this
   is left as it is.  */
static __always_inline uint32_t
trim_should_sample (mstate av, uint64_t now, uint32_t pages)
{
  if (now - av->trim_last_refault > TRIM_WINDOW
      || av->trim_next_sample == 0)
    {
      av->trim_since_sample = 0;
      av->trim_next_sample = TRIM_SAMPLE_AFTER;
    }
  av->trim_last_refault = now;
  uint64_t before = av->trim_since_sample;
  av->trim_since_sample = before + pages;
  uint64_t at;
  if (av->trim_since_sample >= av->trim_next_sample)
    at = av->trim_next_sample;
  else if (av->trim_since_sample >= TRIM_SAMPLE_AFTER
	   && now - av->trim_last_sample >= TRIM_WINDOW)
    at = TRIM_SAMPLE_AFTER;
  else
    return UINT32_MAX;
  /* The page that reaches AT is page AT - BEFORE - 1 of the
     allocation.  */
  uint64_t skip = at > before ? at - before - 1 : 0;
  return MIN (skip, pages - MIN (pages, TRIM_FAULT_PAGES));
}

/* Count PAGES pages of arena AV that are used again after they had been
   free for AGE milliseconds.  */
static void
trim_count_reused (mstate av, uint32_t pages, uint64_t age)
{
  int i = 0;

  while (i < TRIM_BUCKETS - 1 && age >= (2U << i))
    i++;
  av->trim_reused[i] += pages;
}

/* Count the pages that trim_count_alloc has kept for later in arena AV,
   as used again at time NOW, in milliseconds.  */
static void
trim_flush_reused (mstate av, uint64_t now)
{
  if (av->trim_pending_pages != 0 && now >= av->trim_pending_freed)
    trim_count_reused (av, av->trim_pending_pages,
		       now - av->trim_pending_freed);
  av->trim_pending_pages = 0;
}

/* Count the pages in [FIRST, END) taken from VICTIM, including any
   page needed for a new free record.  Both bounds are page aligned.
   While _int_memalign allocates, hold the record instead.  */
static void
trim_count_alloc (mstate av, mchunkptr victim, INTERNAL_SIZE_T size,
		  uint64_t freed, bool released, uintptr_t first, uintptr_t end)
{
  const size_t ps = GLRO (dl_pagesize);

  /* Include temporary allocations for alignment here.  Splitting
     off the excess can itself trigger the next release check.  */
  if (!released && end > first)
    {
      av->trim_took_pages = true;
      if (freed < av->trim_window_start)
	av->trim_took_old_pages = true;
    }

  if (av->trim_no_count)
    {
      av->trim_held_freed = freed;
      av->trim_held_top = false;
      av->trim_held_from = first;
      av->trim_held_to = ALIGN_DOWN ((uintptr_t) victim + size, ps);
      av->trim_held_released_from = released ? first : av->trim_held_to;
      return;
    }
  if (end <= first)
    return;
  uint32_t pages = (end - first) / ps;
  uint64_t now;

  /* Pages that had not been released are counted later, when a page
     that became free at another time is used again or the window ends,
     with the time read then.  So malloc taking piece after piece of the
     same free chunk reads the clock once, not for each piece.  The time
     these pages had been free then counts as longer than it was, which
     can only make the delay longer.  That may be seconds later in a
     program that frees no large chunk meanwhile, so that pages used
     again after milliseconds count as free for seconds, and the arena
     may then release nothing.  This is left as it is: reading the clock
     for each piece would cost each such malloc a reading, and counting
     all pieces with the time of the first would count later pieces as
     free for less time than they were, which could make the delay too
     short and the cost go over the budget.  Each released page costs a
     page fault, so for those the clock is read right away.  */
  if (!released)
    {
      if (av->trim_pending_pages != 0 && freed != av->trim_pending_freed)
	{
	  if (trim_now (&now))
	    trim_flush_reused (av, now);
	  av->trim_pending_pages = 0;
	}
      av->trim_pending_freed = freed;
      av->trim_pending_pages += pages;
      return;
    }

  if (!trim_now (&now) || now < freed)
    return;
  trim_count_reused (av, pages, now - freed);
  uint32_t skip = trim_should_sample (av, now, pages);
  av->trim_refaulted += pages;
  if (now - freed >= av->trim_delay)
    av->trim_refaulted_late += pages;
  if (skip != UINT32_MAX)
    trim_sample_fault (av, victim, first + (uintptr_t) skip * ps, end, now);
}

/* Count both halves before writing the remainder record.  Even a very
   small allocation can move the extra word onto another page.  */
static void __attribute_noinline__
trim_alloc_partial (mstate av, mchunkptr victim, INTERNAL_SIZE_T size,
		    INTERNAL_SIZE_T nb, uint64_t freed, uintptr_t first,
		    uintptr_t end)
{
  size_t ps = GLRO (dl_pagesize);
  uintptr_t hi = ALIGN_DOWN ((uintptr_t) victim + size, ps);
  uintptr_t pos = trim_prefix_end (victim, first, hi, ps);

  trim_count_alloc (av, victim, size, freed, false, first, MIN (pos, end));
  if (av->trim_no_count)
    av->trim_held_released_from = pos;
  else if (pos < end)
    trim_count_alloc (av, victim, size, freed, true, pos, end);
  if (size - nb >= TRIM_MIN_SIZE)
    trim_save_suffix (chunk_at_offset (victim, nb), freed, pos, hi);
}

/* NB bytes at the start of free chunk VICTIM of SIZE bytes in arena AV
   are being allocated.  Count the pages that are used again, and copy
   the record of VICTIM to the rest of the chunk, which stays free.  If
   VICTIM has no record, neither has the rest, so that old data there is
   not taken for a record.  This must be called before the rest of the
   chunk is set up.  An unfinished scan needs its position adjusted
   even when the allocation itself takes less than a page.  */
static __always_inline void
trim_note_alloc (mstate av, mchunkptr victim, INTERNAL_SIZE_T size,
		 INTERNAL_SIZE_T nb)
{
  if (size < TRIM_MIN_SIZE)
    return;

  /* Count complete pages that leave the releasable range.  Never
     charge the page kept for the header each time a small allocation
     at a page boundary is freed back into the same released chunk.
     When the remainder keeps a record, include its first TRIM_KEEP
     bytes at the other end too.  Its record will touch the last of
     those bytes.  The end here is then exactly the first page of the
     next piece, even for pieces smaller than TRIM_KEEP.  */
  const size_t ps = GLRO (dl_pagesize);
  bool keep = size - nb >= TRIM_MIN_SIZE;
  uintptr_t first = ALIGN_UP ((uintptr_t) victim + TRIM_KEEP, ps);
  uintptr_t used = (uintptr_t) victim + nb + (keep ? TRIM_KEEP : 0);
  uintptr_t end = MIN (ALIGN_UP (used, ps),
		       ALIGN_DOWN ((uintptr_t) victim + size, ps));

  /* KEY is CHECK xor the address, so the record moves to the rest of
     the chunk as it is, whether it is valid or not.  */
  struct trim_record *v = trim_record_at (victim);
  uint64_t time = v->time;
  uint64_t key = v->check ^ (uintptr_t) victim;

  if (__glibc_unlikely ((time & TRIM_PARTIAL) != 0) && key == time)
    {
      trim_alloc_partial (av, victim, size, nb, time >> 2, first, end);
      return;
    }
  if ((end > first || __glibc_unlikely (av->trim_no_count)) && key == time)
    trim_count_alloc (av, victim, size, time >> 2, time & TRIM_RELEASED,
		      first, end);

  /* Give the rest of the chunk the record after counting, since writing
     it can fault in the page that trim_count_alloc measures.  */
  if (keep)
    {
      mchunkptr rest = chunk_at_offset (victim, nb);
      struct trim_record *r = trim_record_at (rest);
      r->time = time;
      r->check = key ^ (uintptr_t) rest;
    }
}

/* Free chunk P of SIZE bytes in arena AV, which had been free before,
   has just become part of the top chunk.  If its pages had been
   released, remember them, so that their reuse is counted when the top
   chunk is used.  Only one such range is kept, the larger one.  */
static void
trim_note_top (mstate av, mchunkptr p, INTERNAL_SIZE_T size)
{
  uint64_t freed;
  bool released;

  if (size < TRIM_MIN_SIZE || !trim_record_get (p, &freed, &released))
    return;

  const size_t ps = GLRO (dl_pagesize);
  uintptr_t start = ALIGN_UP ((uintptr_t) p + TRIM_KEEP, ps);
  uintptr_t end = ALIGN_DOWN ((uintptr_t) p + size, ps);
  if (!released)
    start = trim_prefix_end (p, start, end, ps);
  if (end <= start)
    return;

  /* The range kept so far may lie partly outside the top chunk by now.  */
  uintptr_t top = (uintptr_t) av->top;
  uintptr_t top_end = top + chunksize (av->top);
  uintptr_t kept_start = MAX (av->trim_top_start, top);
  uintptr_t kept_end = MIN (av->trim_top_end, top_end);
  if (kept_start < kept_end && kept_end - kept_start >= end - start)
    return;

  av->trim_top_start = start;
  av->trim_top_end = end;
  av->trim_top_freed = freed;
}

/* Restore a released suffix after freeing a realloc remainder or an
   old top chunk.  A perturb fill wrote to the entire chunk.  A probe
   touched at most TRIM_FAULT_PAGES at the front.  Leave those pages
   to the next budgeted scan.  */
static void
trim_restore_suffix (mstate av, mchunkptr p, INTERNAL_SIZE_T size,
		     uint64_t freed, uintptr_t pos)
{
  size_t ps = GLRO (dl_pagesize);
  uintptr_t end = ALIGN_DOWN ((uintptr_t) p + size, ps);

  if (perturb_byte != 0)
    pos = end;
  else if (av->trim_probed == p)
    {
      uintptr_t first = ALIGN_UP ((uintptr_t) p + TRIM_KEEP, ps);
      if (first < end)
	pos = MAX (pos, first + MIN (end - first, TRIM_FAULT_PAGES * ps));
    }
  trim_save_suffix (p, freed, pos, end);
}

/* Record the result of malloc_trim.  A debug fill writes to every
   page before madvise, including any previously released suffix.  */
static void
trim_note_trimmed (mchunkptr p, bool success)
{
  uint64_t freed;
  bool released;

  if (chunksize (p) >= TRIM_MIN_SIZE && trim_record_get (p, &freed, &released))
    trim_record_set (p, freed, success);
}

/* Make the range of released pages of the top chunk of arena AV lie
   inside the top chunk, after the top chunk has shrunk or moved, so
   that memory obtained from the system again is not taken for it.  */
static void
trim_clamp_top (mstate av)
{
  uintptr_t top = (uintptr_t) av->top;

  if (av->trim_top_end == 0)
    return;

  av->trim_top_start = MAX (av->trim_top_start, top);
  av->trim_top_end = MIN (av->trim_top_end, top + chunksize (av->top));
  if (av->trim_top_start >= av->trim_top_end)
    av->trim_top_start = av->trim_top_end = 0;
}

/* The old top chunk OLD_TOP of arena AV has just been freed because the
   arena got memory elsewhere.  START, END and FREED are the range of
   released pages of the top chunk and its time before that.
   trim_probed was cleared before OLD_TOP was freed.  If those pages
   reach the end of OLD_TOP, it gets their record.  When heap_trim
   removes the new heap right away, OLD_TOP becomes the top chunk
   again.  Keep the range for it unless free wrote to it for perturb
   or to measure the fault cost.

   If free merged OLD_TOP with the free chunk before it, OLD_TOP is no
   longer the start of a chunk, and the record written here lies inside
   the merged chunk, whose own record says it is not released.  That
   memory is free, so the record does no harm, and the released pages
   are released again later; checking for this case is not worth it on
   this rare path.  */
static void
trim_note_old_top (mstate av, mchunkptr old_top, uintptr_t start,
		   uintptr_t end, uint64_t freed)
{
  if (av->top == old_top)
    {
      if (perturb_byte != 0 || av->trim_probed == old_top)
	{
	  av->trim_top_start = av->trim_top_end = 0;
	  return;
	}
      av->trim_top_start = start;
      av->trim_top_end = end;
      av->trim_top_freed = freed;
      trim_clamp_top (av);
      return;
    }

  INTERNAL_SIZE_T size = chunksize (old_top);
  const size_t ps = GLRO (dl_pagesize);
  uintptr_t from = ALIGN_UP ((uintptr_t) old_top + TRIM_KEEP, ps);
  uintptr_t to = ALIGN_DOWN ((uintptr_t) old_top + size, ps);
  if (size < TRIM_MIN_SIZE || MAX (start, from) >= MIN (end, to))
    return;
  trim_restore_suffix (av, old_top, size, freed, end < to ? to : start);
}

/* The first NB bytes of the top chunk VICTIM of arena AV are being
   allocated.  Count the pages among them that had been released while
   they were part of a free chunk, as trim_note_alloc does.  Each page
   is counted once, by the first allocation that touches it.  */
static void
trim_note_top_alloc (mstate av, mchunkptr victim, INTERNAL_SIZE_T nb)
{
  const size_t ps = GLRO (dl_pagesize);
  uintptr_t start = MAX (av->trim_top_start, (uintptr_t) victim);
  uintptr_t end = MIN (av->trim_top_end, (uintptr_t) victim + nb);

  /* Leave out the page in which this allocation ends.  */
  av->trim_top_start = MAX (av->trim_top_start,
			    ALIGN_UP ((uintptr_t) victim + nb, ps));
  if (start >= end)
    return;
  if (av->trim_no_count)
    {
      av->trim_held_freed = av->trim_top_freed;
      av->trim_held_top = true;
      av->trim_held_from = ALIGN_DOWN (start, ps);
      av->trim_held_released_from = av->trim_held_from;
      av->trim_held_to = MIN (ALIGN_UP (end, ps), av->trim_top_end);
      return;
    }

  uint64_t now;
  uint64_t freed = av->trim_top_freed;
  if (!trim_now (&now) || now < freed)
    return;

  uint32_t pages = (ALIGN_UP (end, ps) - ALIGN_DOWN (start, ps)) / ps;
  int i = 0;
  while (i < TRIM_BUCKETS - 1 && now - freed >= (2U << i))
    i++;
  av->trim_reused[i] += pages;
  uint32_t skip = trim_should_sample (av, now, pages);
  av->trim_refaulted += pages;
  if (now - freed >= av->trim_delay)
    av->trim_refaulted_late += pages;
  if (skip != UINT32_MAX)
    trim_sample_fault (av, victim, ALIGN_DOWN (start, ps) + (uintptr_t) skip * ps,
		       end, now);
}

/* Estimate the time per page from successful calls only.  Smooth
   ordinary changes, but use the new cost immediately if one call took
   the whole scan.  */
static void
trim_learn_release (mstate av, uint32_t pages, uint64_t elapsed)
{
  if (elapsed == 0)
    return;
  uint32_t cost = MIN (1 + (elapsed - 1) / pages, TRIM_SCAN_NS);
  /* A long stretch of untouched pages can cost almost nothing.
     Give those samples little weight when limiting the size of a
     single call.  A full scan's worth of work can replace the
     estimate at once.  Keep the faster moving estimate below for
     the remaining time within the scan.  */
  uint64_t weight = MIN (elapsed, TRIM_SCAN_NS);
  uint64_t guard = av->trim_release_guard;
  if (guard == 0)
    av->trim_release_guard = cost;
  else
    av->trim_release_guard = (guard * (TRIM_SCAN_NS - weight)
			      + cost * weight) / TRIM_SCAN_NS;
  uint32_t old = av->trim_release_cost;
  if (old == 0 || elapsed >= TRIM_SCAN_NS)
    {
      av->trim_release_cost = cost;
      av->trim_release_error = cost;
    }
  else
    {
      uint32_t error = old > cost ? old - cost : cost - old;
      av->trim_release_cost = (3 * old + cost) / 4;
      av->trim_release_error = (3 * av->trim_release_error + error) / 4;
    }
}

/* Avoid repeatedly ramping up from a probe on every free.  A
   single expensive page can raise the guard sharply.  Keep the
   probe size as a way to recover while still respecting LEFT.  */
static inline uint32_t
trim_release_pages (mstate av, uint64_t left)
{
  if (av->trim_release_cost == 0)
    return 1;
  uint32_t cost = av->trim_release_cost + av->trim_release_error;
  /* A cold probe may itself have seen untouched pages.  Use the
     measured fault time as a second estimate of the cost of touching
     populated pages.  Neither estimate limits a call to less than
     the scale of the probe, unless the actual release cost does.  */
  uint32_t guard = MAX (av->trim_release_guard, av->trim_fault_cost);
  uint32_t limit = MAX (av->trim_probe_pages, TRIM_SCAN_NS / guard);
  return MAX (1U, MIN (limit, left / cost));
}

/* Use the slower of the long-term estimate and the recent estimate
   including its error when deciding whether to combine steps.  */
static inline uint32_t
trim_join_cost (mstate av)
{
  return MAX (av->trim_release_guard,
	      av->trim_release_cost + av->trim_release_error);
}

/* PAGES is an ordinary step.  Only the previous timed call on this
   same stretch of free pages can justify adding to it.  Price that
   work again at the current cost.  A cheap call on untouched pages
   adds little while populated pages are expensive.  A combined call
   can exceed the fault-based limit on one step, so cap the addition
   at a fresh ordinary step even if the last call was enlarged.
   ROOM covers the entire proposed call.  A positive PREVIOUS means
   trim_learn_release has already measured a nonzero cost.  */
static inline uint32_t
trim_join_pages (mstate av, uint32_t pages, uint64_t previous, uint64_t room)
{
  uint32_t cost = trim_join_cost (av);
  uint64_t ordinary = (uint64_t) pages * cost;
  if (room <= ordinary)
    return pages;
  uint64_t extra = MIN (previous, room - ordinary);
  return pages + MIN (pages, extra / cost);
}

/* P leaves its bin.  If the next attempt was to go on from it, let it go
   on from the chunk after it.  Only large bins need this: they lose
   chunks in unlink_chunk alone.  */
static inline void
trim_note_unlink (mstate av, mchunkptr p)
{
  if (__glibc_unlikely (av->trim_next_chunk == p))
    av->trim_next_chunk = p->bk;
}

/* The bins that can hold chunks of TRIM_MIN_SIZE bytes or more are the
   unsorted bin and the large bins from FIRST on.  Return the bin that
   comes after bin I in this order, going back to the unsorted bin after
   the last one.  */
static int
trim_next_bin (int i, int first)
{
  if (i == 1)
    return first;
  if (i == NBINS - 1)
    return 1;
  return i + 1;
}

/* Until the program has used released memory again, estimate the time
   to fault in a released page from up to TRIM_FAULT_PAGES whole pages
   of a free chunk in arena AV that has not been released.  The pages
   are released and touched once.  Nothing is measured if none of the
   first TRIM_PROBE_CHUNKS chunks looked at is suitable; a chunk whose
   pages cannot be released, or that has been released, counts as looked
   at.  A probe that stops without a measurement leaves the next one to
   start at the bin after the one where it stopped, so that bins full of
   such chunks do not keep the probe from the others.

   Such a measurement can take much longer than the faults of the
   program, for instance when it comes right after the program has been
   idle.  A measurement that is lower than the estimate replaces it,
   and a higher one raises it by at most a sixteenth, so that the arena
   starts to release memory and can then measure the faults of the
   program itself.  */
static void
trim_probe_fault (mstate av)
{
  const size_t ps = GLRO (dl_pagesize);
  const int first = largebin_index (TRIM_MIN_SIZE);
  int looked = 0;
  int failed = 0;
  int start_bin = av->trim_probe_bin == 0 ? 1 : av->trim_probe_bin;
  int i = start_bin;
  /* Look at the bins from the other end each time, so that chunks whose
     pages cannot be released do not keep the others from being tried.  */
  bool front = av->trim_probe_front;
  av->trim_probe_front = !front;

  do
    {
      mbinptr bin = bin_at (av, i);

      for (mchunkptr p = front ? bin->fd : bin->bk; p != bin;
	   p = front ? p->fd : p->bk)
	{
	  if (++looked > TRIM_PROBE_CHUNKS)
	    {
	      av->trim_probe_bin = trim_next_bin (i, first);
	      return;
	    }

	  INTERNAL_SIZE_T size = chunksize (p);
	  uintptr_t page = ALIGN_UP ((uintptr_t) p + TRIM_KEEP, ps);
	  uintptr_t end = ALIGN_DOWN ((uintptr_t) p + size, ps);
	  uint64_t freed;
	  bool released;

	  if (size < TRIM_MIN_SIZE || end <= page)
	    continue;
	  bool recorded = trim_record_get (p, &freed, &released);
	  if (recorded && released)
	    continue;

	  /* A probe must not overwrite the extra word or touch pages
	     already returned by a partial release.  */
	  if (recorded && (trim_record_at (p)->time & TRIM_PARTIAL) != 0)
	    {
	      end = trim_scan_position (p, page, end, ps);
	      page = ALIGN_UP ((uintptr_t) p + TRIM_KEEP + sizeof (size_t),
			       ps);
	      if (page >= end)
		continue;
	    }
	  size_t n = MIN ((end - page) / ps, TRIM_FAULT_PAGES);
	  uint64_t start, end_time, before = 0;
	  bool learn = av->trim_release_cost == 0;
	  if (learn && !trim_clock (&before))
	    return;
	  /* A chunk whose pages cannot be released, for instance because
	     one is locked, is skipped, so that the next one is tried, but
	     at most TRIM_PROBE_FAILURES times, so that many such chunks do
	     not keep the arena lock for long.  They are not marked, so that
	     they can be released once their pages are unlocked; the next
	     probe starts at the next bin, so that the chunks of other bins
	     are tried.  Other chunks of the same bin are only tried once the
	     probe has gone through the other bins.  */
	  if (__madvise ((void *) page, n * ps, MADV_DONTNEED) != 0)
	    {
	      if (++failed >= TRIM_PROBE_FAILURES)
		{
		  av->trim_probe_bin = trim_next_bin (i, first);
		  return;
		}
	      continue;
	    }
	  av->trim_probed = p;
	  if (!trim_clock (&start))
	    return;
	  for (size_t j = 0; j < n; j++)
	    *(volatile char *) (page + j * ps) = 0;
	  if (!trim_clock (&end_time) || end_time <= start)
	    return;
	  av->trim_probe_pages = MAX (av->trim_probe_pages, n);
	  if (learn && start > before)
	    trim_learn_release (av, n, start - before);
	  uint64_t cost = MIN ((end_time - start) / n, UINT32_MAX);
	  cost = MAX (cost, 1);

	  uint64_t estimate = av->trim_fault_cost;
	  if (estimate == 0 || cost < estimate)
	    estimate = cost;
	  else
	    estimate = MIN (cost, estimate + estimate / 16 + 1);
	  av->trim_fault_cost = estimate;
	  return;
	}

      i = trim_next_bin (i, first);
    }
  while (i != start_bin);
}

/* The time that trim_probe_fault takes counts as time spent releasing
   pages, so that it stays within the budget.  */
static uint64_t
trim_measure_fault (mstate av)
{
  uint64_t start, end;

  if (!trim_clock (&start))
    return TRIM_SCAN_NS;
  trim_probe_fault (av);
  /* If the final reading fails, charge the scan allowance and stop.  */
  uint64_t spent = (trim_clock (&end) && end >= start
		    ? end - start : TRIM_SCAN_NS);
  av->trim_release_time += spent;
  av->trim_credit -= spent;
  return spent;
}

/* Choose a delay from the reuse history of arena AV over DURATION ms.
   The caller has measured the cost of a page fault.  */
static uint32_t
trim_choose_delay (mstate av, uint64_t duration)
{
  uint64_t fault = av->trim_fault_cost;

  /* In the past windows, a page that was used again after being
     free for 2^I ms or more would have been released and faulted
     in again with a delay of 2^I ms.  Find the shortest delay whose
     faults cost no more than the budget for the same time, in
     nanoseconds.

     The time to release pages does not count here.  It is paid from
     trim_credit, which pays the faults too, so that over
     TRIM_CREDIT_WINDOWS windows the arena spends no more than its
     budget, except for faults beyond the debt of one window, see
     below.  Counted here as well, the release of memory freed after
     a peak, which is not used again, made the delay longer, and the
     arena stopped releasing for a few windows after each peak.

     If waiting one bucket longer would avoid more faults than
     would remain, prefer that delay.  For example, when most
     reuse is just past the cutoff, doubling the delay avoids
     releasing the working set.  The cutoff follows this arena's
     reuse times and fault cost.  */
  uint64_t budget = duration * 1000 * mp_.trim_overhead;
  uint32_t delay = TRIM_DELAY_NEVER;
  uint64_t pages = budget / fault;
  uint64_t reused = 0;
  for (int i = TRIM_BUCKETS - 1; i >= 0; i--)
    {
      reused += av->trim_reused[i];
      if (reused > pages)
	break;
      delay = 1U << i;
      if (delay < TRIM_DELAY_MAX
	  && av->trim_reused[i] > reused - av->trim_reused[i])
	delay *= 2;
    }

  /* A delay that fits the total budget can still release the same
     pages over and over.  Extend it when the estimated fault cost
     of a bucket per window exceeds the budget earned by waiting
     one bucket longer.  In a full window, stop at the first gap.
     Reuse after a long pause alone should not make the arena keep
     pages through the pause.

     During the first, partial window, there are few observations.
     A thread may have reused pages immediately and again after
     being scheduled back in, with nothing in between.  Include
     both groups in the provisional decision.  */
  for (int i = 0; i < TRIM_BUCKETS - 1; ++i)
    {
      uint32_t extra = 1U << i;
      if (av->trim_reused[i] * fault > budget * extra / TRIM_WINDOW)
	delay = MAX (delay, 2 * extra);
      else if (duration >= TRIM_WINDOW)
	break;
    }
  return delay;
}

/* End the current window of arena AV at time NOW, in milliseconds, and
   choose the trim delay for the next window.  */
static void
trim_update_delay (mstate av, uint64_t now)
{
  /* A window counts for at most TRIM_PAUSE_MAX milliseconds, so that a
     long pause, during which nothing is used again, does not make room
     for a burst of releases afterwards.  */
  uint64_t window = MIN (now - av->trim_window_start, TRIM_PAUSE_MAX);
  uint64_t fault = av->trim_fault_cost;

  /* Add this window to the sums over past windows.  */
  av->trim_past_window_time += window;
  av->trim_past_release_time += av->trim_release_time;

  /* Keep the current delay until the fault cost has been measured.  */
  if (fault != 0)
    {
      uint32_t delay = trim_choose_delay (av, av->trim_past_window_time);

      /* If the faults of this window alone cost more than its budget,
	 back off whatever the estimate says.  Only pages that had been
	 free for the current delay or longer count: those released under
	 an earlier, shorter delay would not be released now, and counted
	 too, they made a delay that had just grown grow again, up to
	 TRIM_DELAY_NEVER.  */
      uint64_t cost = av->trim_refaulted_late * fault;
      if (cost > window * 1000 * mp_.trim_overhead
	  && av->trim_delay != TRIM_DELAY_NEVER)
	{
	  uint32_t longer = TRIM_DELAY_NEVER;
	  if (av->trim_delay < TRIM_DELAY_MAX)
	    longer = av->trim_delay * 2;
	  delay = MAX (delay, longer);
	}

      if (delay != av->trim_delay)
	LIBC_PROBE (memory_trim_delay, 3, av, av->trim_delay, delay);
      av->trim_delay = delay;
    }

  av->trim_credit -= (int64_t) av->trim_refaulted * fault;

  /* The faults have happened and cannot be undone; what the debt does is
     keep the arena from releasing until the budget has paid it off.  A
     new peak that uses much memory again that was released long before,
     with a fault cost measured high on a busy machine, made the debt so
     large that with 1% the arena released nothing for over 30 s, and
     kept 1 GB.  So the debt is at most the budget of one window.  Faults
     that keep costing more than the budget still make the delay longer
     above.  With the fault cost measured 8 times as high, the steady
     phase of peak-then-steady kept 219 MB on average, against 265 MB
     with a debt of up to TRIM_CREDIT_WINDOWS windows and 493 MB without
     a limit.  */
  av->trim_credit = MAX (av->trim_credit,
			 -((int64_t) TRIM_WINDOW * 1000 * mp_.trim_overhead));

  /* Halve the sums so that older windows count less.  */
  for (int i = 0; i < TRIM_BUCKETS; i++)
    av->trim_reused[i] /= 2;
  av->trim_past_release_time /= 2;
  av->trim_past_window_time /= 2;
  av->trim_refaulted = 0;
  av->trim_refaulted_late = 0;
  av->trim_release_time = 0;
  av->trim_window_start = now;
}

/* _int_memalign returns the first NB bytes of chunk P of arena AV, out of
   memory whose record it held.  Count the pages of P among those that
   can have been released, and sample the faults on them, as
   trim_note_alloc does.  The pages sampled are inside P, so that the
   parts that _int_memalign has freed are not written to.  The parts
   before and after P that _int_memalign frees get new records from free,
   as if they had just become free and had not been released; they are
   only released later than they could be, or released again.  */
static void
trim_note_held (mstate av, mchunkptr p, INTERNAL_SIZE_T nb)
{
  const size_t ps = GLRO (dl_pagesize);
  uintptr_t start = MAX (ALIGN_DOWN ((uintptr_t) p, ps), av->trim_held_from);
  uintptr_t end = MIN (ALIGN_UP ((uintptr_t) p + nb, ps), av->trim_held_to);
  uint64_t now;
  uint64_t freed = av->trim_held_freed;

  /* If the memory came from the released part of the top chunk, and the
     part after P that _int_memalign freed went back into the top chunk,
     the released pages of that part are in the top chunk again.
     trim_note_top_alloc moved the start of the released range past
     them, or trim_clamp_top dropped the range if they were all of it, so
     give them back to the range, so that they are counted when malloc
     uses them again.  Not with perturb, which wrote to them when
     _int_malloc took them.  If that part starts at a page boundary, the
     header of the new top chunk was written in its first page, which is
     then counted once as released when it is not; one page per call, on
     this rare path, so it is left as it is.  */
  uintptr_t tail = MAX (ALIGN_UP ((uintptr_t) p + nb, ps),
			av->trim_held_from);
  if (av->trim_held_top && perturb_byte == 0
      && (uintptr_t) av->top == (uintptr_t) p + nb
      && tail < av->trim_held_to)
    {
      if (av->trim_top_end == 0)
	{
	  av->trim_top_start = tail;
	  av->trim_top_end = av->trim_held_to;
	  av->trim_top_freed = av->trim_held_freed;
	}
      else
	av->trim_top_start = MIN (av->trim_top_start, tail);
      trim_clamp_top (av);
    }

  av->trim_held_to = 0;
  if (start >= end || !trim_now (&now) || now < freed)
    return;

  uint32_t pages = (end - start) / ps;
  int i = 0;
  while (i < TRIM_BUCKETS - 1 && now - freed >= (2U << i))
    i++;
  av->trim_reused[i] += pages;
  start = MAX (start, av->trim_held_released_from);
  if (start < end)
    {
      pages = (end - start) / ps;
      av->trim_refaulted += pages;
      if (now - freed >= av->trim_delay)
	av->trim_refaulted_late += pages;

      /* _int_malloc has already touched the pages with the perturb
	 fill.  Count those faults, but do not overwrite the fill or
	 measure a second touch.  */
      if (perturb_byte != 0)
	return;
      uint32_t skip = trim_should_sample (av, now, pages);
      if (skip != UINT32_MAX)
	trim_sample_fault (av, p, start + (uintptr_t) skip * ps, end, now);
    }
}

/* Set *SPENT to the time since START, in nanoseconds, or to LIMIT if
   the clock cannot be read, so that the caller stops.  *SPENT never
   decreases.  */
static bool
trim_update_spent (uint64_t start, uint64_t limit, uint64_t *spent)
{
  uint64_t now;

  if (!trim_clock (&now) || now < start)
    {
      *spent = MAX (*spent, limit);
      return false;
    }
  *spent = MAX (*spent, now - start);
  return true;
}

/* Release the pages of the free chunks in arena AV that have stayed
   unused for longer than the trim delay.  */
static void __attribute_noinline__
trim_release_idle (mstate av)
{
  /* trim_skip goes below 0 while every free calls this function; keep it
     from wrapping around.  */
  if (av->trim_skip < 0)
    av->trim_skip = 0;
  /* Use the time that trim_note_free has just read, unless it is older
     than what this function has seen, as when it comes from another
     path than free.  Otherwise read the clock.  If it reads the same
     millisecond as the last time, large chunks are being freed many
     times per millisecond, and the frees that follow without a time from
     trim_note_free skip this function, twice as many each time this
     happens again, up to TRIM_SKIP_MAX, see trim_check_release.  Once
     a millisecond has passed between two readings, every free calls it
     again.  Reading the clock costs more than a free in a tight loop, so
     this keeps the cost of such loops low.  After a burst of frees, an
     attempt can then wait for up to TRIM_SKIP_MAX more frees; only the
     release is late, not the records.  */
  uint64_t now = av->trim_free_time;
  av->trim_free_time = 0;
  if (now == 0 || now < MAX (av->trim_last_release, av->trim_window_start))
    {
      if (!trim_now (&now))
	return;
      if (now == av->trim_clock_time)
	av->trim_skip_next = MIN (2 * av->trim_skip_next + 1, TRIM_SKIP_MAX);
      else
	av->trim_skip_next = 0;
      av->trim_skip = av->trim_skip_next;
      av->trim_clock_time = now;
    }

  /* After yielding partway through a chunk, measure how soon the
     program came back.  Do this on the very next check, even if the
     arena still has to earn credit.  Otherwise a wait for credit
     would look like spare time on a busy thread.  */
  if (av->trim_partial_end != 0)
    {
      uint64_t t;
      uint32_t room = 0;
      if (trim_clock (&t) && t > av->trim_partial_end)
	{
	  uint64_t away = t - av->trim_partial_end;
	  /* Only use time left after allowing for a scan on both
	     sides of the gap.  One late wakeup can be followed by
	     a short gap as requests catch up.  Require room in
	     both of the last two gaps before doing extra work.  */
	  if (away > 2 * TRIM_SCAN_NS)
	    room = MIN (away - 2 * TRIM_SCAN_NS, TRIM_SCAN_NS);
	}
      av->trim_spare = MIN (room, av->trim_previous_spare);
      av->trim_previous_spare = room;
      av->trim_partial_end = 0;
    }

  bool first_use = av->trim_delay == 0;
  if (first_use)
    {
      /* Start with the longest delay.  */
      av->trim_delay = TRIM_DELAY_MAX;
      av->trim_window_start = now;
      av->trim_last_release = now;
      av->trim_credit_time = now;
      av->trim_next_bin = 1;
    }

  bool paused = now >= av->trim_credit_time + TRIM_WINDOW;
  /* Milliseconds since the last release check, before updating
     trim_credit_time.  */
  uint64_t gap = now > av->trim_credit_time ? now - av->trim_credit_time : 0;

  /* Earn the budget for the time since the last call.  This happens on
     every call, also while the delay is TRIM_DELAY_NEVER, when the
     probes are paid.  The whole time pays off what is owed, including the
     faults of the window that ends below, before the credit is capped,
     so that how often this runs does not change what is earned.  */
  if (now > av->trim_credit_time)
    {
      /* At most 2^32 ms, about 50 days, which keeps the product far
	 below INT64_MAX.  */
      uint64_t earned = MIN (now - av->trim_credit_time,
			     (uint64_t) 1 << 32);
      av->trim_credit += (int64_t) earned * 1000 * mp_.trim_overhead;
      av->trim_credit_time = now;
    }

  /* The delay can only be chosen once the cost of a page fault is
     known.  Until it can be measured on memory that the program uses
     again, estimate it on first use and then once per window.  While the
     arena releases nothing, no memory is used again after a release, so
     an estimate that came out too high could keep the arena from
     releasing for good; it then probes once every TRIM_RECHECK_WINDOWS
     windows, whether it has measured before or not, and a probe that
     measures less replaces the estimate.  It does not probe in every
     such window, since the probe counts against the budget and could
     keep the cost over it by itself.  A probe can measure less than the
     faults of the program cost, since it touches pages right after
     releasing them, while the program may use them after being idle.
     The arena then releases memory again until samples of the faults of
     the program raise the estimate and stop releases again, so
     where those faults cost much more than the probe, the cost goes
     over the budget for a few windows out of every TRIM_RECHECK_WINDOWS or
     more.  Keeping a measured estimate instead would let one sample that
     came out too high keep the arena from releasing for good.  The probe
     runs before the checks of the allowance below; it is bounded
     instead, by TRIM_PROBE_FAILURES chunks that fail and one that is
     measured.  */
  bool window_done = now - av->trim_window_start >= TRIM_WINDOW;
  bool probe = av->trim_last_sample == 0 && (first_use || window_done);
  if (window_done)
    {
      av->trim_scan_left = 0;
      av->trim_trial = false;
      bool stopped = av->trim_delay == TRIM_DELAY_NEVER;
      if (stopped)
	probe = false;
      if (stopped || (av->trim_delay > 1 && av->trim_fault_cost != 0
		      && av->trim_last_sample < av->trim_window_start))
	{
	  if (++av->trim_stale_windows == TRIM_RECHECK_WINDOWS)
	    {
	      av->trim_stale_windows = 0;
	      if (stopped)
		probe = true;
	      else
		{
		  /* A finite delay can prevent sampling too.  If
		     pages are reused after 300 ms and we wait 512 ms,
		     the estimate may never change.  A probe in free
		     can be cold when reuse is warm.  Let the program
		     reuse a sample of released pages instead.  */
		  av->trim_trial = true;
		  av->trim_trial_pages = 0;
		}
	    }
	}
      else
	av->trim_stale_windows = 0;
    }
  uint64_t probe_time = probe ? trim_measure_fault (av) : 0;

  /* Do not release a batch's pages as it starts reusing them after a
     pause.  Wait for the time the arena needs to earn the fault cost
     of TRIM_SAMPLE_AFTER pages.  Use the estimate from the probe above
     if there was no estimate yet.  Allow at least one clock tick.

     On further reuse of pages freed before this window, postpone the
     scan for up to one attempt's worth of time, within the window.
     An extended wait exceeds TRIM_ATTEMPT_MS.  Only that kind of
     wait can be renewed after a second pause, so isolated requests
     cannot keep renewing the initial wait.  */
  if (av->trim_took_pages && paused
      && (av->trim_resume_until == 0
	  || av->trim_resume_until > TRIM_ATTEMPT_MS))
    {
      uint64_t cost = (uint64_t) av->trim_fault_cost * TRIM_SAMPLE_AFTER;
      uint64_t rate = (uint64_t) mp_.trim_overhead * 1000;
      av->trim_resume_until = MIN (TRIM_ATTEMPT_MS, 1 + cost / rate);
    }
  else if (av->trim_resume_until != 0)
    {
      uint64_t age = now - av->trim_window_start;
      if (age >= av->trim_resume_until)
	av->trim_resume_until = 0;
      else if (av->trim_took_old_pages && age != 0)
	av->trim_resume_until = MIN (TRIM_WINDOW, age + TRIM_ATTEMPT_MS);
    }
  av->trim_took_pages = false;
  av->trim_took_old_pages = false;

  if (window_done)
    {
      trim_flush_reused (av, now);
      trim_update_delay (av, now);
      av->trim_started = true;
    }
  else if (!av->trim_started && av->trim_fault_cost != 0
	   && av->trim_reused[0] >= TRIM_SAMPLE_AFTER
	   && av->trim_credit >= (int64_t) TRIM_SCAN_NS)
    {
      /* A busy arena may already have a sample's worth of short
	 reuses and the credit for a scan.  Choose a provisional
	 delay, but retain the entire first window.  Moving the
	 accounting boundary can put the next peak's faults just
	 before it and stop releases as the peak subsides.  */
      trim_flush_reused (av, now);
      uint32_t delay = trim_choose_delay (av, now - av->trim_window_start);
      if (delay != av->trim_delay)
	LIBC_PROBE (memory_trim_delay, 3, av, av->trim_delay, delay);
      av->trim_delay = delay;
      av->trim_started = true;
    }
  /* The cap comes after the probe and the faults of the window that ends
     are paid.  Those faults cannot be told apart into the ones before
     and the ones after an idle time, so after a long idle time, faults
     and a probe that come once the program is awake are paid from the
     idle time as well, also from the part that the cap would have
     dropped: with 1%, after 30 s idle and faults of 150 ms, the credit
     is 100 ms where paying in the order of time would leave -50 ms.
     Over the whole time, the arena still spends no more than its
     budget, apart from the debt that trim_update_delay forgives, so
     this is left as it is.  */
  av->trim_credit = MIN (av->trim_credit,
			 ((int64_t) TRIM_CREDIT_WINDOWS * TRIM_WINDOW * 1000
			  * mp_.trim_overhead));

  /* Normally start at most two scans per delay.  If the last scan
     ran out of time while releasing pages, the remaining pages have
     already waited.  In that case wait only for the search cost.
     A continuation spends the rest of the same allowance.  */
  uint64_t elapsed = now - av->trim_last_release;
  uint64_t interval = av->trim_search_wait;
  if (!av->trim_backlog)
    interval = MAX (av->trim_delay / 2, interval);
  if (av->trim_resume_until != 0 || av->trim_delay == TRIM_DELAY_NEVER
      || (av->trim_scan_left == 0 && elapsed < MAX (interval, 1)))
    return;

  /* Spend at most the budget of TRIM_ATTEMPT_MS or TRIM_SCAN_NS,
     whichever is smaller, before starting another madvise.  This
     includes the time spent looking for idle chunks under the lock.

     Memory freed after a peak is released with the budget that the
     arena saved before, so that it goes back within a few seconds
     instead of at the rate of the budget: in peak-then-steady, with 1%,
     the steady phase kept 156 to 160 MB instead of 207 MB.  The cost is that
     within TRIM_CREDIT_WINDOWS windows, an arena can spend more than its
     budget for a while; over that time, it spends no more than the
     budget, except for faults beyond the debt that trim_update_delay
     allows.  */
  av->trim_last_release = now;
  if (av->trim_credit <= 0 || probe_time >= TRIM_SCAN_NS)
    return;
  /* Yield to the caller after about the time it takes to fault in a
     sample.  If finding the next chunk is expensive, allow enough
     work to pay for the search.  trim_search_wait is the time needed
     to earn four times the last search cost.  */
  uint64_t slice = MAX ((uint64_t) av->trim_fault_cost * TRIM_SAMPLE_AFTER,
			(uint64_t) av->trim_search_wait * 1000
			* mp_.trim_overhead);
  /* When the preceding scan ran out of time, a free on every
     clock tick can otherwise keep the credit so close to zero that
     most of it goes on tiny calls.  Save up for a slice if frees
     are frequent, or a full scan if they are sparse.  Continue a
     scan already in progress with the time it has left.  */
  uint64_t scan = MIN ((uint64_t) TRIM_ATTEMPT_MS * 1000
		       * mp_.trim_overhead, TRIM_SCAN_NS - probe_time);
  /* Scale a short slice up to a full scan as frees get further apart.
     For gaps over one millisecond allow one sample per millisecond,
     using the more expensive of releasing and faulting in the pages.
     Bound GAP before multiplying.  */
  if (gap > 1)
    {
      uint64_t release = (uint64_t) av->trim_release_cost * TRIM_SAMPLE_AFTER;
      uint64_t sample = MAX (slice, release);
      slice = sample != 0 && gap <= scan / sample ? gap * sample : scan;
    }
  bool continuing = av->trim_scan_left != 0;
  uint64_t step = slice != 0 ? MIN (slice, scan) : scan;
  /* When there is room for more work, allow more steps in this scan.
     Combining adjacent steps below never increases this target.  */
  uint64_t target = MAX (step, MIN (av->trim_spare, scan));
  /* Frees close together can share a scan.  Once another scan is
     due and fully funded, avoid a separate trip through the bins for
     just the tail of the old allowance.  Nothing has been charged
     for the unused time, so take the new allowance from credit.  */
  if (continuing && av->trim_backlog && elapsed >= MAX (interval, 1)
      && av->trim_scan_left < target && (uint64_t) av->trim_credit >= target)
    continuing = false;
  if (!continuing && av->trim_backlog && (uint64_t) av->trim_credit < target)
    return;
  av->trim_spare = 0;
  uint64_t allowance = MIN ((uint64_t) av->trim_credit, scan);
  if (continuing)
    allowance = MIN (allowance, av->trim_scan_left);
  av->trim_scan_left = 0;
  uint64_t batch = allowance;
  uint64_t start;
  uint64_t spent = 0;
  uint64_t madvise_time = 0;
  bool unfinished = false;
  int looked = 0;
  if (!trim_clock (&start))
    return;

  /* Release pages of the base page size, as malloc_trim does.  This
     splits transparent huge pages that are only partly free.  */
  const size_t ps = GLRO (dl_pagesize);

  /* Look at the bins that can hold chunks of TRIM_MIN_SIZE bytes or
     more, going on from where the last attempt stopped.  In a large bin
     that is the chunk at which the allowance ran out: passing thousands
     of released chunks again in every attempt can take longer than
     releasing the others, and the arena then waits until it has earned
     that time.  If the allowance runs out in the unsorted bin, the next
     attempt looks at it again from its other end, and the one after that
     at the next bin.  Look once more at a bin that was not looked at from
     its end.  */
  const int first = largebin_index (TRIM_MIN_SIZE);
  for (int n = NBINS - first + 1 + (av->trim_next_chunk != NULL);
       n > 0 && spent < allowance; n--)
    {
      mbinptr bin = bin_at (av, av->trim_next_bin);
      bool front = av->trim_from_front;
      mchunkptr p = av->trim_next_chunk;
      av->trim_next_chunk = NULL;
      if (p == NULL)
	p = front ? bin->fd : bin->bk;

      for (; p != bin && spent < allowance;
	   p = front ? p->fd : p->bk)
	{
	  if (++looked % TRIM_CLOCK_CHUNKS == 0)
	    {
	      trim_update_spent (start, allowance, &spent);
	      if (spent >= allowance)
		break;
	    }

	  INTERNAL_SIZE_T size = chunksize (p);
	  uint64_t freed;
	  bool released;

	  if (size < TRIM_MIN_SIZE
	      || !trim_record_get (p, &freed, &released)
	      || released || freed >= now)
	    continue;

	  bool early = now - freed < av->trim_delay;
	  if (early && (!av->trim_trial
			|| av->trim_trial_pages >= TRIM_SAMPLE_AFTER))
	    continue;
	  uintptr_t lo = ALIGN_UP ((uintptr_t) p + TRIM_KEEP, ps);
	  uintptr_t hi = ALIGN_DOWN ((uintptr_t) p + size, ps);
	  if (hi <= lo)
	    continue;
	  bool retry = (trim_record_at (p)->time & TRIM_FLAGS) == TRIM_RETRY;
	  if (retry && early)
	    continue;
	  uintptr_t pos = trim_scan_position (p, lo, hi, ps);
	  uintptr_t initial = pos;

	  trim_update_spent (start, allowance, &spent);
	  if (spent >= allowance)
	    break;

	  /* Admit a trial only if the remaining pages of this chunk
	     fit.  Count only the steps that succeed.  */
	  if (early)
	    {
	      uint64_t budget = MIN ((uint64_t) av->trim_credit - spent,
				     (uint64_t) TRIM_WINDOW * 1000
				     * mp_.trim_overhead);
	      if ((pos - lo) / ps + av->trim_trial_pages
		  > budget / av->trim_fault_cost)
		continue;
	    }

	  /* Take pages from the high end.  Recompute the next step
	     after every call, including the first one on a new arena.  */
	  uint64_t previous = 0;
	  bool failed = false;
	  while (pos > lo && spent < allowance)
	    {
	      uint64_t left = allowance - spent;
	      /* Allow a first page to correct an expensive observation
		 only on a new scan.  A continuation already released pages
		 on the previous free.  Recheck after the bin search.  */
	      if ((continuing || madvise_time != 0)
		  && left < av->trim_release_cost)
		{
		  allowance = batch = spent;
		  break;
		}
	      /* Prefer finishing a chunk in one call.  If it fits a
		 fresh step, avoid splitting it just to spend the last
		 part of this scan.  Also avoid a final call smaller
		 than a probe unless that would finish the chunk.
		 Always make progress after an expensive search.  */
	      size_t remaining = (pos - lo) / ps;
	      uint32_t pages = trim_release_pages (av, MIN (left, step));
	      if (remaining > pages && left < step
		  && madvise_time > spent - madvise_time
		  && (pages < av->trim_probe_pages
		      || remaining <= trim_release_pages (av, step)))
		{
		  allowance = batch = spent;
		  break;
		}
	      uint32_t single = pages;
	      if (previous != 0 && pages < remaining && spent < target)
		pages = trim_join_pages (av, pages, previous,
					 MIN (target, allowance) - spent);
	      pages = MIN (pages, remaining);
	      uintptr_t page = pos - (size_t) pages * ps;
	      uint64_t before = spent;
	      int ok = release_free_pages (av, p, pos - (uintptr_t) p,
					   page - (uintptr_t) p, ps);
	      /* A locked page can reject the same high range on every
		 scan.  Let the next scan try below it.  Keep the cursor
		 separate from the claim that a suffix was released.  */
	      bool blocked = ok < 0 && errno == EINVAL;
	      bool timed = trim_update_spent (start, allowance, &spent);
	      if (ok <= 0)
		{
		  failed = true;
		  /* If an enlarged range failed, leave it for an ordinary
		     step on the next scan before skipping any of it.  */
		  if (blocked && pages <= single && !early
		      && (page > lo || retry))
		    {
		      retry = true;
		      pos = page;
		    }
		  break;
		}
	      pos = page;
	      if (!timed)
		break;
	      uint64_t elapsed_ns = spent - before;
	      madvise_time += elapsed_ns;
	      /* A stretch of untouched pages can make even the high
		 estimate cheap.  If a call breaks that prediction, it
		 may have crossed into populated pages.  Yield before
		 pricing the next call from that mixed observation.  */
	      bool change = false;
	      if (pos > lo && spent < allowance && !early && !retry)
		{
		  uint32_t cost = av->trim_release_cost + av->trim_release_error;
		  bool missed = elapsed_ns > (uint64_t) pages * cost;
		  change = missed && cost < av->trim_release_guard;
		  previous = missed ? 0 : elapsed_ns;
		}
	      trim_learn_release (av, pages, elapsed_ns);

	      /* Yield only if the search itself was cheap enough to
		 make progress on the next free.  */
	      if ((madvise_time >= target || change)
		  && madvise_time > spent - madvise_time)
		allowance = MIN (allowance, spent);
	      if (pos > lo && spent < allowance)
		trim_update_spent (start, allowance, &spent);
	    }
	  if (pos < initial)
	    {
	      /* After a pass with a gap, retry from the high end.
		 Only an uninterrupted pass can mark the chunk released.  */
	      if (retry && pos > lo)
		trim_record_progress (p, freed, (hi - pos) / ps, true);
	      else if (retry)
		trim_record_set (p, freed, false);
	      else
		trim_save_suffix (p, freed, pos, hi);
	      if (early)
		av->trim_trial_pages = MIN (av->trim_trial_pages
					    + (initial - pos) / ps,
					    TRIM_SAMPLE_AFTER);
	    }
	  if (pos > lo && spent >= allowance)
	    {
	      unfinished = pos < initial && !retry;
	      /* Do not let a chunk that fails hold up the others.  */
	      if (failed)
		p = front ? p->fd : p->bk;
	      break;
	    }
	}

      trim_update_spent (start, allowance, &spent);

      /* If the allowance ran out before the end of the bin, start with
	 the same bin next time.  The unsorted bin loses chunks without
	 trim_note_unlink, so start from its other end, and after both ends
	 with the next bin, so that it does not keep the others from being
	 looked at.  */
      if (p != bin)
	{
	  if (av->trim_next_bin != 1)
	    {
	      av->trim_next_chunk = p;
	      break;
	    }
	  av->trim_from_front = !front;
	  if (front)
	    av->trim_next_bin = trim_next_bin (av->trim_next_bin, first);
	  break;
	}

      av->trim_from_front = false;
      av->trim_next_bin = trim_next_bin (av->trim_next_bin, first);
    }

  /* A long scan may span several clock ticks.  Wait from its end so
     the next free in the same burst does not immediately start another.  */
  if (!unfinished)
    av->trim_previous_spare = 0;
  if (madvise_time != 0)
    {
      if (unfinished)
	av->trim_partial_end = start + spent;
      uint64_t done;
      if (trim_now (&done) && done > now)
        av->trim_last_release = done;
    }
  /* Resume at the bin and the chunk selected above, subject to the
     credit check on the next free.  trim_note_unlink keeps the chunk
     valid after the unlock.  */
  if (allowance < batch && spent < batch
      && batch - spent >= av->trim_release_cost)
    av->trim_scan_left = batch - spent;
  av->trim_release_time += spent;
  av->trim_credit -= spent;

  /* Aim to spend at most a quarter of the budget on searching.
     Several parts of one scan can run before the next wait.  */
  uint64_t search_time = spent - madvise_time;
  av->trim_backlog = madvise_time > search_time && spent >= allowance;
  av->trim_search_wait = MIN (search_time * 4 / (1000 * mp_.trim_overhead),
			      UINT32_MAX);
}

/* ------------------- Support for multiple arenas -------------------- */
#include "arena.c"

/*
   Debugging support

   These routines make a number of assertions about the states
   of data structures that should be true at all times. If any
   are not true, it's very likely that a user program has somehow
   trashed memory. (It's also possible that there is a coding error
   in malloc. In which case, please report it!)
 */

#if !MALLOC_DEBUG

# define check_chunk(A, P)
# define check_free_chunk(A, P)
# define check_inuse_chunk(A, P)
# define check_malloced_chunk(A, P, N)
# define check_malloc_state(A)

#else

# define check_chunk(A, P)              do_check_chunk (A, P)
# define check_free_chunk(A, P)         do_check_free_chunk (A, P)
# define check_inuse_chunk(A, P)        do_check_inuse_chunk (A, P)
# define check_malloced_chunk(A, P, N)   do_check_malloced_chunk (A, P, N)
# define check_malloc_state(A)         do_check_malloc_state (A)

/*
   Properties of all chunks
 */

static void
do_check_chunk (mstate av, mchunkptr p)
{
  unsigned long sz = chunksize (p);

  if (!chunk_is_mmapped (p))
    {
      /* min and max possible addresses assuming contiguous allocation */
      char *max_address = (char *) (av->top) + chunksize (av->top);
      char *min_address = max_address - av->system_mem;

      /* Has legal address ... */
      if (p != av->top)
        {
          if (contiguous (av))
            {
              assert (((char *) p) >= min_address);
              assert (((char *) p + sz) <= ((char *) (av->top)));
            }
        }
      else
        {
          /* top size is always at least MINSIZE */
          assert ((unsigned long) (sz) >= MINSIZE);
          /* top predecessor always marked inuse */
          assert (prev_inuse (p));
        }
    }
  else
    {
      /* chunk is page-aligned */
      assert ((mmap_size (p) & (GLRO (dl_pagesize) - 1)) == 0);
      /* mem is aligned */
      assert (!misaligned_chunk (p));
    }
}

/*
   Properties of free chunks
 */

static void
do_check_free_chunk (mstate av, mchunkptr p)
{
  INTERNAL_SIZE_T sz = chunksize_nomask (p) & ~(PREV_INUSE | NON_MAIN_ARENA);
  mchunkptr next = chunk_at_offset (p, sz);

  do_check_chunk (av, p);

  /* Chunk must claim to be free ... */
  assert (!inuse (p));
  assert (!chunk_is_mmapped (p));

  /* Unless a special marker, must have OK fields */
  if ((unsigned long) (sz) >= MINSIZE)
    {
      assert ((sz & MALLOC_ALIGN_MASK) == 0);
      assert (!misaligned_chunk (p));
      /* ... matching footer field */
      assert (prev_size (next_chunk (p)) == sz);
      /* ... and is fully consolidated */
      assert (prev_inuse (p));
      assert (next == av->top || inuse (next));

      /* ... and has minimally sane links */
      assert (p->fd->bk == p);
      assert (p->bk->fd == p);
    }
  else /* markers are always of size SIZE_SZ */
    assert (sz == SIZE_SZ);
}

/*
   Properties of inuse chunks
 */

static void
do_check_inuse_chunk (mstate av, mchunkptr p)
{
  mchunkptr next;

  do_check_chunk (av, p);

  if (chunk_is_mmapped (p))
    return; /* mmapped chunks have no next/prev */

  /* Check whether it claims to be in use ... */
  assert (inuse (p));

  next = next_chunk (p);

  /* ... and is surrounded by OK chunks.
     Since more things can be checked with free chunks than inuse ones,
     if an inuse chunk borders them and debug is on, it's worth doing them.
   */
  if (!prev_inuse (p))
    {
      /* Note that we cannot even look at prev unless it is not inuse */
      mchunkptr prv = prev_chunk (p);
      assert (next_chunk (prv) == p);
      do_check_free_chunk (av, prv);
    }

  if (next == av->top)
    {
      assert (prev_inuse (next));
      assert (chunksize (next) >= MINSIZE);
    }
  else if (!inuse (next))
    do_check_free_chunk (av, next);
}

/*
   Properties of chunks at the point they are malloced
 */

static void
do_check_malloced_chunk (mstate av, mchunkptr p, INTERNAL_SIZE_T s)
{
  INTERNAL_SIZE_T sz = chunksize_nomask (p) & ~(PREV_INUSE | NON_MAIN_ARENA);

  if (!chunk_is_mmapped (p))
    {
      assert (av == arena_for_chunk (p));
      if (chunk_main_arena (p))
        assert (av == &main_arena);
      else
        assert (av != &main_arena);
    }

  do_check_inuse_chunk (av, p);

  /* Legal size ... */
  assert ((sz & MALLOC_ALIGN_MASK) == 0);
  assert ((unsigned long) (sz) >= MINSIZE);
  /* ... and alignment */
  assert (!misaligned_chunk (p));
  /* chunk is less than MINSIZE more than request */
  assert ((long) (sz) - (long) (s) >= 0);
  assert ((long) (sz) - (long) (s + MINSIZE) < 0);

  /*
     ... plus,  must obey implementation invariant that prev_inuse is
     always true of any allocated chunk; i.e., that each allocated
     chunk borders either a previously allocated and still in-use
     chunk, or the base of its memory arena. This is ensured
     by making all allocations from the `lowest' part of any found
     chunk.
   */

  assert (prev_inuse (p));
}


/*
   Properties of malloc_state.

   This may be useful for debugging malloc, as well as detecting user
   programmer errors that somehow write into malloc_state.

   If you are extending or experimenting with this malloc, you can
   probably figure out how to hack this routine to print out or
   display chunk addresses, sizes, bins, and other instrumentation.
 */

static void
do_check_malloc_state (mstate av)
{
  int i;
  mchunkptr p;
  mchunkptr q;
  mbinptr b;
  unsigned int idx;
  INTERNAL_SIZE_T size;
  unsigned long total = 0;

  /* internal size_t must be no wider than pointer type */
  assert (sizeof (INTERNAL_SIZE_T) <= sizeof (char *));

  /* alignment is a power of 2 */
  assert ((MALLOC_ALIGNMENT & (MALLOC_ALIGNMENT - 1)) == 0);

  /* Check the arena is initialized. */
  assert (av->top != 0);

  /* No memory has been allocated yet, so doing more tests is not possible.  */
  if (av->top == initial_top (av))
    return;

  /* pagesize is a power of 2 */
  assert (powerof2(GLRO (dl_pagesize)));

  /* A contiguous main_arena is consistent with sbrk_base.  */
  if (av == &main_arena && contiguous (av))
    assert ((char *) mp_.sbrk_base + av->system_mem ==
            (char *) av->top + chunksize (av->top));

  /* check normal bins */
  for (i = 1; i < NBINS; ++i)
    {
      b = bin_at (av, i);

      /* binmap is accurate (except for bin 1 == unsorted_chunks) */
      if (i >= 2)
        {
          unsigned int binbit = get_binmap (av, i);
          int empty = last (b) == b;
          if (!binbit)
            assert (empty);
          else if (!empty)
            assert (binbit);
        }

      for (p = last (b); p != b; p = p->bk)
        {
          /* each chunk claims to be free */
          do_check_free_chunk (av, p);
          size = chunksize (p);
          total += size;
          if (i >= 2)
            {
              /* chunk belongs in bin */
              idx = bin_index (size);
              assert (idx == i);
              /* lists are sorted */
              assert (p->bk == b ||
                      (unsigned long) chunksize (p->bk) >= (unsigned long) chunksize (p));

              if (!in_smallbin_range (size))
                {
                  if (p->fd_nextsize != NULL)
                    {
                      if (p->fd_nextsize == p)
                        assert (p->bk_nextsize == p);
                      else
                        {
                          if (p->fd_nextsize == first (b))
                            assert (chunksize (p) < chunksize (p->fd_nextsize));
                          else
                            assert (chunksize (p) > chunksize (p->fd_nextsize));

                          if (p == first (b))
                            assert (chunksize (p) > chunksize (p->bk_nextsize));
                          else
                            assert (chunksize (p) < chunksize (p->bk_nextsize));
                        }
                    }
                  else
                    assert (p->bk_nextsize == NULL);
                }
            }
          else if (!in_smallbin_range (size))
            assert (p->fd_nextsize == NULL && p->bk_nextsize == NULL);
          /* chunk is followed by a legal chain of inuse chunks */
          for (q = next_chunk (p);
               (q != av->top && inuse (q) &&
                (unsigned long) (chunksize (q)) >= MINSIZE);
               q = next_chunk (q))
            do_check_inuse_chunk (av, q);
        }
    }

  /* the trees of free chunks */
  size_t count = 0, released = 0;
  total = 0;
  for (i = 0; i < 2; i++)
    if (av->line_root[i] != NULL)
      assert (av->line_root[i]->parent == NULL);
  for (struct line_node *n = line_successor (av, NULL), *m; n != NULL; n = m)
    {
      m = line_successor (av, n);
      assert (m == NULL || m > n);
      assert (line_has (&n->chunk));
      do_check_free_chunk (av, &n->chunk);
      size = chunksize (&n->chunk);
      assert (size >= TRIM_MIN_SIZE);
      assert (n->released <= (uintptr_t) n + size);
      for (i = 0; i < 2; i++)
        if (n->child[i] != NULL)
          {
            assert (n->child[i]->parent == n);
            assert (n->child[i]->key <= n->key);
          }
      assert (!line_pull (n));
      assert (n->released >= (uintptr_t) n);
      released += (uintptr_t) n + size - n->released;
      total += size;
      count++;
    }
  assert (total == av->line_free);
  assert (released == av->line_released);
  assert (count == av->line_count);

  /* top chunk is OK */
  check_chunk (av, av->top);
}
#endif /* MALLOC_DEBUG */


/* ----------------- Support for debugging hooks -------------------- */
#if IS_IN (libc)
#include "hooks.c"
#endif


/* ----------- Routines dealing with system allocation -------------- */

/* The largest size of a huge page at which mmap_whole lets blocks start.
   TO LEARN: 2 MiB, that of pages of 4 KiB, since it was only measured with
   these.  With pages of 16 or 64 KiB a huge page has 32 or 512 MiB: a block of
   which only a part is written would take all of that, and clearing it at once
   keeps the program waiting.  From: how long a page fault in such a block
   takes.  */
#define MMAP_HUGE_MAX (2 * 1024 * 1024)

/* Whether the system uses huge pages for a new mapping, always or since malloc
   asks for them.  If not, blocks at the boundaries of huge pages have no fewer
   page faults, and many of them compete for the same places in the caches of
   addresses: 128 of them took 37% more time to read together on an arm64
   processor.  The library reads the default at load time, while the program
   can still open files.  Before then, or if it cannot read the setting, do
   not assume that mappings get huge pages.  */
static int mmap_thp_mode = thp_mode_unknown;

static bool
mmap_gets_huge (void)
{
  /* hugetlb=0 sets thp_mode_never even on an 'always' host.  */
  if (mp_.thp_mode != thp_mode_unknown)
    return (mp_.thp_mode == thp_mode_always
	    || (mp_.thp_mode == thp_mode_madvise && mp_.thp_pagesize != 0));
  int m = atomic_load_relaxed (&mmap_thp_mode);
  return m == thp_mode_always;
}

/* The size of a mapping that has one page and then only whole huge pages, for a
   block that needs SIZE bytes of whole pages, or 0 if that does not fit to it.
   The page is for the header: malloc writes it, and the system would give a
   whole huge page for that, also to a block that the program never writes.
   A block that is at least a huge page and would use more than half of its last
   one gets all of it.  Others stay as they are: if they started at the boundary
   of a huge page too, there would be holes between them and their last part
   would only get small pages.
   TO LEARN: the size of a huge page is computed, see heap_huge_page.  The half
   is an estimate, not measured: fewer page faults for the last part, against
   up to 1 MiB more memory, less than a third of the block, if the program writes
   all of it.  Blocks below a huge page are left out so that they never use twice
   of what they need.
   If the program writes only a part of a block, the rest of the last huge page it
   wrote to is in memory too, up to 2 MiB.  Measured with blocks of 4 MiB on 5
   x86-64 and arm64 machines with huge pages always on and a fixed mmap threshold:
   53 to 79% less time to fill 8 blocks.  With 64 blocks, 8 to 62% less time to
   write a quarter of each but 49 to 211% more for only 100 kB, which is 33 to
   157 microseconds a block, and 133 MiB in memory instead of 12 to 55.  From: how
   much of its large blocks the program writes, which the system can tell with
   mincore.
   A block that free can learn mmap_threshold from does not get so large that
   free can not: each later one would be mapped and filled by the system again. */
static size_t
mmap_whole (size_t size, size_t pagesize)
{
  size_t huge = heap_huge_page (), rest = (size - pagesize) % huge;
  if (huge > MMAP_HUGE_MAX || size - pagesize < huge
      || (rest != 0 && rest <= huge / 2))
    return 0;
  size_t whole = rest == 0 ? size : size + huge - rest;
  if (size - CHUNK_HDR_SZ <= DEFAULT_MMAP_THRESHOLD_MAX
      && whole - CHUNK_HDR_SZ > DEFAULT_MMAP_THRESHOLD_MAX)
    return 0;
  return whole;
}

/* From this size on, in bytes, each mapped block starts at another place.
   TO LEARN: 2 MiB, the smallest that was measured.  Smaller blocks have fewer
   places in 1/64 of their size, 4 for 128 KiB, and up to a page more memory is a
   larger part of them.  From: how many blocks the program reads together, which
   only the processor knows.  */
#define MMAP_PLACE_MIN (2 * 1024 * 1024)

/* How far apart, in bytes, the starts of blocks from mmap_place are, one after
   the other.  If all blocks started at the same place of a page, the same part of
   each would have the same place in the first cache, and if it is the same place
   of a huge page, in the others too: a program that read 32 blocks of 4 MiB
   together took 2.7 times as long then on an x86-64 processor.
   TO LEARN: 9 lines of 64 bytes, measured: of 1, 3, 5, 9 and 17 lines, this was
   the best in the worst of 18 ways to read, on 8 machines with 5 kinds of x86-64
   and arm64 processors that always use huge pages.  With it and the huge pages,
   these took 30% less time on average than if the system places the blocks.  Not
   all do: 16 or 32 blocks of 5.7, 7.6 or 16 MiB took 11 to 32% more on one of
   these processors, and also more with all other steps; the reason is not known.
   An odd number, since multiples of a power of 2 have fewer different places in a
   cache.  Processors with other lines were not measured.  From: the lines and the
   ways of the caches, which not every system tells.  */
#define MMAP_STEP (9 * 64)

/* How far a chunk can be moved from its usual place.
   TO LEARN: the places are in 1/64 of the block, an estimate: so much more memory
   and so many small pages are used at most, apart from the rest of a page, and
   half of that on average.  Those are 114 places for a block of 4 MiB.  From: how
   many blocks the program reads together, which only the processor knows.
   A block that free can learn mmap_threshold from stays one, as in mmap_whole. */
static inline size_t
mmap_room (size_t block)
{
  size_t room = block / 64;
  if (block - CHUNK_HDR_SZ <= DEFAULT_MMAP_THRESHOLD_MAX)
    room = MIN (room, DEFAULT_MMAP_THRESHOLD_MAX + CHUNK_HDR_SZ - block);
  return room;
}

/* Map *SIZE bytes for a block and some pages in front, so that the chunk starts
   at another place for each block.  If WHOLE, from mmap_whole, is not 0, map this
   many instead, and so that after the pages in front and one more is the boundary
   of a huge page.  The system uses a huge page only if all of it is mapped.  Set
   *SIZE to all that is mapped, and *OFFSET to where the chunk starts in it.  */
static char *
mmap_place (size_t *size, size_t *offset, size_t pagesize, size_t whole)
{
  static unsigned int count;
  int err = errno;
  size_t huge = heap_huge_page (), extra = whole != 0 ? huge - pagesize : 0;
  size_t block = whole != 0 ? whole : *size, room = mmap_room (block);
  size_t place = atomic_fetch_add_relaxed (&count, 1)
		 % (room / MMAP_STEP + 1) * MMAP_STEP;
  size_t front = ALIGN_UP (place, pagesize), all = front + block;
  char *mm = (char *) MMAP (NULL, all + extra,
			    extra_mmap_prot | PROT_READ | PROT_WRITE, 0);
  if (mm != MAP_FAILED)
    {
      size_t before = 0;
      if (whole != 0)
	before = -((uintptr_t) mm + front + pagesize) % huge;
      /* Cutting out part of a mapping can fail if the kernel would have to
	 split it.  Keep any such pages in the mapping that free will release.
	 Count a prefix in the offset as well, so the chunk stays in place.  */
      size_t kept = 0;
      if (before != 0 && __munmap (mm, before) != 0)
	kept = before;
      if (before != extra
	  && __munmap (mm + before + all, extra - before) != 0)
	all += extra - before;
      mm += before - kept;
      *size = all + kept;
      *offset += front - place + kept;
    }
  /* There can still be room for the block alone.  */
  __set_errno (err);
  return mm;
}

/* Allocate a mmap chunk - used for large block sizes or as a fallback.
   Round up size to nearest page.  Add padding if MALLOC_ALIGNMENT is
   larger than CHUNK_HDR_SZ.  Add CHUNK_HDR_SZ at the end so that mmap
   chunks have the same layout as regular chunks.  */

static void *
sysmalloc_mmap (INTERNAL_SIZE_T nb, size_t pagesize, int extra_flags)
{
  size_t padding = MALLOC_ALIGNMENT - CHUNK_HDR_SZ;
  size_t size = ALIGN_UP (nb + padding + CHUNK_HDR_SZ, pagesize);

  char *mm = MAP_FAILED;
  if (extra_flags == 0 && size >= MMAP_PLACE_MIN)
    {
      /* Blocks at boundaries have holes between them, so that each is a mapping
	 of its own for the system, which has a limit for these: 65530 is usual,
	 and DEFAULT_MMAP_MAX is 65536.  Others usually lie next to each other and
	 count as one.
	 TO LEARN: half of the blocks, an estimate that leaves the rest to other
	 mappings of the program.  From: the limit, in a file of the system that a
	 program may not be able to read.  */
      size_t whole = atomic_load_relaxed (&mp_.n_mmaps) < mp_.n_mmaps_max / 2
		     ? mmap_whole (size, pagesize) : 0;
      if (whole != 0 && !mmap_gets_huge ())
	whole = 0;
      mm = mmap_place (&size, &padding, pagesize, whole);
    }
  if (mm == MAP_FAILED)
    mm = (char *) MMAP (NULL, size, extra_mmap_prot | PROT_READ | PROT_WRITE,
			extra_flags);
  if (mm == MAP_FAILED)
    return mm;
  if (extra_flags == 0)
    madvise_thp (mm, size);

  __set_vma_name (mm, size, " glibc: malloc");

  mchunkptr p = mmap_set_chunk ((uintptr_t)mm, size, padding, extra_flags != 0);

  /* update statistics */
  int new = atomic_fetch_add_relaxed (&mp_.n_mmaps, 1) + 1;
  atomic_max (&mp_.max_n_mmaps, new);

  unsigned long sum;
  sum = atomic_fetch_add_relaxed (&mp_.mmapped_mem, size) + size;
  atomic_max (&mp_.max_mmapped_mem, sum);

  check_chunk (NULL, p);

  return chunk2mem (p);
}

/*
   Allocate memory using mmap() based on S and NB requested size, aligning to
   PAGESIZE if required.  The EXTRA_FLAGS is used on mmap() call.  If the call
   succeeds S is updated with the allocated size.  This is used as a fallback
   if MORECORE fails.
 */
static void *
sysmalloc_mmap_fallback (size_t *s, size_t size, size_t minsize,
			  size_t pagesize, int extra_flags)
{
  size = ALIGN_UP (size, pagesize);

  /* If we are relying on mmap as backup, then use larger units */
  if (size < minsize)
    size = minsize;

  char *mbrk = (char *) (MMAP (NULL, size,
			       extra_mmap_prot | PROT_READ | PROT_WRITE,
			       extra_flags));
  if (mbrk == MAP_FAILED)
    return MAP_FAILED;

  if (extra_flags == 0)
    madvise_thp (mbrk, size);

  *s = size;
  return mbrk;
}

static void *
sysmalloc (INTERNAL_SIZE_T nb, mstate av)
{
  mchunkptr old_top;              /* incoming value of av->top */
  INTERNAL_SIZE_T old_size;       /* its size */
  char *old_end;                  /* its end address */

  size_t size;                      /* arg to first MORECORE or mmap call */
  char *brk;                      /* return value from MORECORE */

  long correction;                /* arg to 2nd MORECORE call */
  char *snd_brk;                  /* 2nd return val */

  INTERNAL_SIZE_T front_misalign; /* unusable bytes at front of new space */
  INTERNAL_SIZE_T end_misalign;   /* partial page left at end of new space */
  char *aligned_brk;              /* aligned offset into brk */

  mchunkptr p;                    /* the allocated/returned chunk */
  mchunkptr remainder;            /* remainder from allocation */
  unsigned long remainder_size;   /* its size */


  size_t pagesize = GLRO (dl_pagesize);
  bool tried_mmap = av != NULL && av->no_mmap;


  /*
     If have mmap, and the request size meets the mmap threshold, and
     the system supports mmap, and there are few enough currently
     allocated mmapped regions, try to directly map this request
     rather than expanding top.
   */

  if (av == NULL
      || ((unsigned long) (nb) >= (unsigned long) (mp_.mmap_threshold)
	  && (mp_.n_mmaps < mp_.n_mmaps_max) && !tried_mmap))
    {
      char *mm;
      if (mp_.hp_pagesize > 0 && nb >= mp_.hp_pagesize)
	{
	  /* There is no need to issue the THP madvise call if Huge Pages are
	     used directly.  */
	  mm = sysmalloc_mmap (nb, mp_.hp_pagesize, mp_.hp_flags);
	  if (mm != MAP_FAILED)
	    return mm;
	}
      mm = sysmalloc_mmap (nb, pagesize, 0);
      if (mm != MAP_FAILED)
	return mm;
      tried_mmap = true;
    }

  /* There are no usable arenas and mmap also failed.  */
  if (av == NULL)
    return NULL;

  /* Record incoming configuration of top */

  old_top = av->top;
  old_size = chunksize (old_top);
  old_end = (char *) (chunk_at_offset (old_top, old_size));

  brk = snd_brk = (char *) (MORECORE_FAILURE);

  /*
     If not the first time through, we require old_size to be
     at least MINSIZE and to have prev_inuse set.
   */

  assert ((old_top == initial_top (av) && old_size == 0) ||
          ((unsigned long) (old_size) >= MINSIZE &&
           prev_inuse (old_top) &&
           ((unsigned long) old_end & (pagesize - 1)) == 0));

  /* Precondition: not enough current space to satisfy nb request */
  assert ((unsigned long) (old_size) < (unsigned long) (nb + MINSIZE));


  if (av != &main_arena)
    {
      heap_info *old_heap, *heap;
      size_t old_heap_size;

      /* First try to extend the current heap. */
      old_heap = heap_for_ptr (old_top);
      old_heap_size = old_heap->size;
      if ((long) (MINSIZE + nb - old_size) > 0
          && grow_heap (old_heap, MINSIZE + nb - old_size) == 0)
        {
          av->system_mem += old_heap->size - old_heap_size;
          set_head (old_top, (((char *) old_heap + old_heap->size) - (char *) old_top)
                    | PREV_INUSE);
        }
      else if ((heap = new_heap (nb + (MINSIZE + sizeof (*heap)), mp_.top_pad,
				 heap_used (av, old_heap))))
        {
          /* Use a newly allocated heap.  The old one does not need the rest of
	     its last huge page.  */
          int err = errno;
          shrink_heap (old_heap, 0);
          __set_errno (err);
          heap->ar_ptr = av;
          heap->prev = old_heap;
          av->system_mem += heap->size;
          /* Set up the new top.  */
          top (av) = chunk_at_offset (heap, sizeof (*heap));
          set_head (top (av), (heap->size - sizeof (*heap)) | PREV_INUSE);

          /* Setup fencepost and free the old top chunk with a multiple of
             MALLOC_ALIGNMENT in size. */
          /* The fencepost takes at least MINSIZE bytes, because it might
             become the top chunk again later.  Note that a footer is set
             up, too, although the chunk is marked in use. */
          old_size = (old_size - MINSIZE) & ~MALLOC_ALIGN_MASK;
          set_head (chunk_at_offset (old_top, old_size + CHUNK_HDR_SZ),
		    0 | PREV_INUSE);
          if (old_size >= MINSIZE)
            {
              set_head (chunk_at_offset (old_top, old_size),
			CHUNK_HDR_SZ | PREV_INUSE);
              set_foot (chunk_at_offset (old_top, old_size), CHUNK_HDR_SZ);
              set_head (old_top, old_size | PREV_INUSE | NON_MAIN_ARENA);
              uintptr_t trim_start = av->trim_top_start;
              uintptr_t trim_end = av->trim_top_end;
              uint64_t trim_freed = av->trim_top_freed;
              av->trim_probed = NULL;
              /* The new top chunk is for this request: do not trim it.  */
              av->line_skip = MAX (av->line_skip, 2);
              _int_free_merge_chunk (av, old_top, chunksize (old_top));
              if (__glibc_unlikely (trim_enabled ()))
                trim_note_old_top (av, old_top, trim_start, trim_end,
                                   trim_freed);
            }
          else
            {
              set_head (old_top, (old_size + CHUNK_HDR_SZ) | PREV_INUSE);
              set_foot (old_top, (old_size + CHUNK_HDR_SZ));
            }
        }
      else if (!tried_mmap)
	{
	  /* We can at least try to use to mmap memory.  If new_heap fails
	     it is unlikely that trying to allocate huge pages will
	     succeed.  */
	  char *mm = sysmalloc_mmap (nb, pagesize, 0);
	  if (mm != MAP_FAILED)
	    return mm;
	}
    }
  else     /* av == main_arena */


    { /* Request enough space for nb + pad + overhead */
      size = nb + mp_.top_pad + MINSIZE;

      /*
         If contiguous, we can subtract out existing space that we hope to
         combine with new space. We add it back later only if
         we don't actually get contiguous space.
       */

      if (contiguous (av))
        size -= old_size;

      /*
         Round to a multiple of page size or huge page size.
         If MORECORE is not contiguous, this ensures that we only call it
         with whole-page arguments.  And if MORECORE is contiguous and
         this is not first time through, this preserves page-alignment of
         previous calls. Otherwise, we correct to page-align below.
       */

      if (__glibc_unlikely (mp_.thp_pagesize != 0))
	{
	  uintptr_t lastbrk = (uintptr_t) MORECORE (0);
	  uintptr_t top = ALIGN_UP (lastbrk + size, mp_.thp_pagesize);
	  size = top - lastbrk;
	}
      else
	size = ALIGN_UP (size, GLRO(dl_pagesize));

      /*
         Don't try to call MORECORE if argument is so big as to appear
         negative. Note that since mmap takes size_t arg, it may succeed
         below even if we cannot call MORECORE.
       */

      if ((ssize_t) size > 0)
        {
          brk = (char *) (MORECORE ((long) size));
	  if (brk != (char *) (MORECORE_FAILURE))
	    madvise_thp (brk, size);
          LIBC_PROBE (memory_sbrk_more, 2, brk, size);
        }

      if (brk == (char *) (MORECORE_FAILURE))
        {
          /*
             If have mmap, try using it as a backup when MORECORE fails or
             cannot be used. This is worth doing on systems that have "holes" in
             address space, so sbrk cannot extend to give contiguous space, but
             space is available elsewhere.  Note that we ignore mmap max count
             and threshold limits, since the space will not be used as a
             segregated mmap region.
           */

	  size_t fallback_size = nb + mp_.top_pad + MINSIZE;
	  char *mbrk = MAP_FAILED;
	  if (mp_.hp_pagesize > 0)
	    mbrk = sysmalloc_mmap_fallback (&size, fallback_size,
					    mp_.hp_pagesize,
					    mp_.hp_pagesize, mp_.hp_flags);
	  if (mbrk == MAP_FAILED)
	    mbrk = sysmalloc_mmap_fallback (&size, fallback_size,
	                                    MMAP_AS_MORECORE_SIZE,
	                                    pagesize, 0);
	  if (mbrk != MAP_FAILED)
	    {
	      __set_vma_name (mbrk, fallback_size, " glibc: malloc");

	      /* Record that we no longer have a contiguous sbrk region.  After the first
		 time mmap is used as backup, we do not ever rely on contiguous space
		 since this could incorrectly bridge regions.  */
	      set_noncontiguous (av);

	      /* We do not need, and cannot use, another sbrk call to find end */
	      brk = mbrk;
	      snd_brk = brk + size;
	    }
        }

      if (brk != (char *) (MORECORE_FAILURE))
        {
          if (mp_.sbrk_base == NULL)
            mp_.sbrk_base = brk;
          av->system_mem += size;

          /*
             If MORECORE extends previous space, we can likewise extend top size.
           */

          if (brk == old_end && snd_brk == (char *) (MORECORE_FAILURE))
            set_head (old_top, (size + old_size) | PREV_INUSE);

          else if (contiguous (av) && old_size && brk < old_end)
	    /* Oops!  Someone else killed our space..  Can't touch anything.  */
	    malloc_printerr ("break adjusted to free malloc space");

          /*
             Otherwise, make adjustments:

           * If the first time through or noncontiguous, we need to call sbrk
              just to find out where the end of memory lies.

           * We need to ensure that all returned chunks from malloc will meet
              MALLOC_ALIGNMENT

           * If there was an intervening foreign sbrk, we need to adjust sbrk
              request size to account for fact that we will not be able to
              combine new space with existing space in old_top.

           * Almost all systems internally allocate whole pages at a time, in
              which case we might as well use the whole last page of request.
              So we allocate enough more memory to hit a page boundary now,
              which in turn causes future contiguous calls to page-align.
           */

          else
            {
              front_misalign = 0;
              end_misalign = 0;
              correction = 0;
              aligned_brk = brk;

              /* handle contiguous cases */
              if (contiguous (av))
                {
                  /* Count foreign sbrk as system_mem.  */
                  if (old_size)
                    av->system_mem += brk - old_end;

                  /* Guarantee alignment of first new chunk made from this space */

                  front_misalign = (INTERNAL_SIZE_T) chunk2mem (brk) & MALLOC_ALIGN_MASK;
                  if (front_misalign > 0)
                    {
                      /*
                         Skip over some bytes to arrive at an aligned position.
                         We don't need to specially mark these wasted front bytes.
                         They will never be accessed anyway because
                         prev_inuse of av->top (and any chunk created from its start)
                         is always true after initialization.
                       */

                      correction = MALLOC_ALIGNMENT - front_misalign;
                      aligned_brk += correction;
                    }

                  /*
                     If this isn't adjacent to existing space, then we will not
                     be able to merge with old_top space, so must add to 2nd request.
                   */

                  correction += old_size;

                  /* Extend the end address to hit a page boundary */
                  end_misalign = (INTERNAL_SIZE_T) (brk + size + correction);
                  correction += (ALIGN_UP (end_misalign, pagesize)) - end_misalign;

                  assert (correction >= 0);
                  snd_brk = (char *) (MORECORE (correction));

                  /*
                     If can't allocate correction, try to at least find out current
                     brk.  It might be enough to proceed without failing.

                     Note that if second sbrk did NOT fail, we assume that space
                     is contiguous with first sbrk. This is a safe assumption unless
                     program is multithreaded but doesn't use locks and a foreign sbrk
                     occurred between our first and second calls.
                   */

                  if (snd_brk == (char *) (MORECORE_FAILURE))
                    {
                      correction = 0;
                      snd_brk = (char *) (MORECORE (0));
                    }
		  else
		    madvise_thp (snd_brk, correction);
                }

              /* handle non-contiguous cases */
              else
                {
                  if (MALLOC_ALIGNMENT == CHUNK_HDR_SZ)
                    /* MORECORE/mmap must correctly align */
                    assert (((unsigned long) chunk2mem (brk) & MALLOC_ALIGN_MASK) == 0);
                  else
                    {
                      front_misalign = (INTERNAL_SIZE_T) chunk2mem (brk) & MALLOC_ALIGN_MASK;
                      if (front_misalign > 0)
                        {
                          /*
                             Skip over some bytes to arrive at an aligned position.
                             We don't need to specially mark these wasted front bytes.
                             They will never be accessed anyway because
                             prev_inuse of av->top (and any chunk created from its start)
                             is always true after initialization.
                           */

                          aligned_brk += MALLOC_ALIGNMENT - front_misalign;
                        }
                    }

                  /* Find out current end of memory */
                  if (snd_brk == (char *) (MORECORE_FAILURE))
                    {
                      snd_brk = (char *) (MORECORE (0));
                    }
                }

              /* Adjust top based on results of second sbrk */
              if (snd_brk != (char *) (MORECORE_FAILURE))
                {
                  av->top = (mchunkptr) aligned_brk;
                  set_head (av->top, (snd_brk - aligned_brk + correction) | PREV_INUSE);
                  av->system_mem += correction;

                  /*
                     If not the first time through, we either have a
                     gap due to foreign sbrk or a non-contiguous region.  Insert a
                     double fencepost at old_top to prevent consolidation with space
                     we don't own. These fenceposts are artificial chunks that are
                     marked as inuse and are in any case too small to use.  We need
                     two to make sizes and alignments work out.
                   */

                  if (old_size != 0)
                    {
                      /*
                         Shrink old_top to insert fenceposts, keeping size a
                         multiple of MALLOC_ALIGNMENT. We know there is at least
                         enough space in old_top to do this.
                       */
                      old_size = (old_size - 2 * CHUNK_HDR_SZ) & ~MALLOC_ALIGN_MASK;
                      set_head (old_top, old_size | PREV_INUSE);

                      /*
                         Note that the following assignments completely overwrite
                         old_top when old_size was previously MINSIZE.  This is
                         intentional. We need the fencepost, even if old_top otherwise gets
                         lost.
                       */
		      set_head (chunk_at_offset (old_top, old_size),
				CHUNK_HDR_SZ | PREV_INUSE);
		      set_head (chunk_at_offset (old_top,
						 old_size + CHUNK_HDR_SZ),
				CHUNK_HDR_SZ | PREV_INUSE);

                      /* If possible, release the rest. */
                      if (old_size >= MINSIZE)
                        {
                          uintptr_t trim_start = av->trim_top_start;
                          uintptr_t trim_end = av->trim_top_end;
                          uint64_t trim_freed = av->trim_top_freed;
                          av->trim_probed = NULL;
                          av->line_skip = MAX (av->line_skip, 2);
                          _int_free_merge_chunk (av, old_top, chunksize (old_top));
                          if (__glibc_unlikely (trim_enabled ()))
                            trim_note_old_top (av, old_top, trim_start,
                                               trim_end, trim_freed);
                        }
                    }
                }
            }
        }
    } /* if (av !=  &main_arena) */

  if ((unsigned long) av->system_mem > (unsigned long) (av->max_system_mem))
    av->max_system_mem = av->system_mem;
  check_malloc_state (av);

  /* finally, do the allocation */
  p = av->top;
  size = chunksize (p);

  /* check that one of the above allocation paths succeeded */
  if ((unsigned long) (size) >= (unsigned long) (nb + MINSIZE))
    {
      av->line_top = MAX (av->line_top, (uintptr_t) p + nb);
      if (__glibc_unlikely (trim_enabled ()))
        {
          trim_clamp_top (av);
          if (av->trim_top_start < av->trim_top_end)
            trim_note_top_alloc (av, p, nb);
        }

      remainder_size = size - nb;
      remainder = chunk_at_offset (p, nb);
      av->top = remainder;
      set_head (p, nb | PREV_INUSE | (av != &main_arena ? NON_MAIN_ARENA : 0));
      set_head (remainder, remainder_size | PREV_INUSE);
      check_malloced_chunk (av, p, nb);
      return chunk2mem (p);
    }

  /* catch all failure paths */
  __set_errno (ENOMEM);
  return NULL;
}


/*
   systrim is an inverse of sorts to sysmalloc.  It gives memory back
   to the system (via negative arguments to sbrk) if there is unused
   memory at the `high' end of the malloc pool. It is called
   automatically by free() when top space exceeds the trim
   threshold. It is also called by the public malloc_trim routine.  It
   returns 1 if it actually released any memory, else 0.
 */

static int
systrim (size_t pad, mstate av)
{
  long top_size;         /* Amount of top-most memory */
  long extra;            /* Amount to release */
  long released;         /* Amount actually released */
  char *current_brk;     /* address returned by pre-check sbrk call */
  char *new_brk;         /* address returned by post-check sbrk call */
  long top_area;

  top_size = chunksize (av->top);

  top_area = top_size - MINSIZE - 1;
  if (top_area <= pad)
    return 0;

  /* Release in pagesize units and round down to the nearest page.  */
  if (__glibc_unlikely (mp_.thp_pagesize != 0))
    extra = ALIGN_DOWN (top_area - pad, mp_.thp_pagesize);
  else
    extra = ALIGN_DOWN (top_area - pad, GLRO(dl_pagesize));

  if (extra == 0)
    return 0;

  /*
     Only proceed if end of memory is where we last set it.
     This avoids problems if there were foreign sbrk calls.
   */
  current_brk = (char *) (MORECORE (0));
  if (current_brk == (char *) (av->top) + top_size)
    {
      /*
         Attempt to release memory. We ignore MORECORE return value,
         and instead call again to find out where new end of memory is.
         This avoids problems if first call releases less than we asked,
         of if failure somehow altered brk value. (We could still
         encounter problems if it altered brk in some very bad way,
         but the only thing we can do is adjust anyway, which will cause
         some downstream failure.)
       */

      MORECORE (-extra);
      new_brk = (char *) (MORECORE (0));

      LIBC_PROBE (memory_sbrk_less, 2, new_brk, extra);

      if (new_brk != (char *) MORECORE_FAILURE)
        {
          released = (long) (current_brk - new_brk);

          if (released != 0)
            {
              /* Success. Adjust top. */
              av->system_mem -= released;
              set_head (av->top, (top_size - released) | PREV_INUSE);
              check_malloc_state (av);
              return 1;
            }
        }
    }
  return 0;
}

static void
munmap_chunk (mchunkptr p)
{
  size_t pagesize = GLRO (dl_pagesize);

  assert (chunk_is_mmapped (p));

  uintptr_t mem = (uintptr_t) chunk2mem (p);
  uintptr_t block = mmap_base (p);
  size_t total_size = mmap_size (p);
  /* Unfortunately we have to do the compilers job by hand here.  Normally
     we would test BLOCK and TOTAL-SIZE separately for compliance with the
     page size.  But gcc does not recognize the optimization possibility
     (in the moment at least) so we combine the two values into one before
     the bit test.  */
  if (__glibc_unlikely ((block | total_size) & (pagesize - 1)) != 0
      || __glibc_unlikely ((mem & MALLOC_ALIGN_MASK) != 0))
    malloc_printerr ("munmap_chunk(): invalid pointer");

  atomic_fetch_add_relaxed (&mp_.n_mmaps, -1);
  atomic_fetch_add_relaxed (&mp_.mmapped_mem, -total_size);

  /* If munmap failed the process virtual memory address space is in a
     bad shape.  Just leave the block hanging around, the process will
     terminate shortly anyway since not much can be done.  */
  __munmap ((char *) block, total_size);
}

#if HAVE_MREMAP

static mchunkptr
mremap_chunk (mchunkptr p, size_t new_size)
{
  bool is_hp = mmap_is_hp (p);
  size_t pagesize = is_hp ? mp_.hp_pagesize : GLRO (dl_pagesize);
  INTERNAL_SIZE_T offset = mmap_base_offset (p);
  char *cp;

  assert (chunk_is_mmapped (p));

  uintptr_t block = mmap_base (p);
  uintptr_t mem = (uintptr_t) chunk2mem(p);
  size_t total_size = mmap_size (p);
  if (__glibc_unlikely ((block | total_size) & (pagesize - 1)) != 0
      || __glibc_unlikely ((mem & MALLOC_ALIGN_MASK) != 0))
    malloc_printerr("mremap_chunk(): invalid pointer");

  /* Note the extra CHUNK_HDR_SZ overhead as in mmap_chunk(). */
  size_t whole = mmap_whole (ALIGN_UP (new_size + CHUNK_HDR_SZ, pagesize),
			     pagesize);
  size_t front = -(block + pagesize) % heap_huge_page ();
  new_size = ALIGN_UP (new_size + offset + CHUNK_HDR_SZ, pagesize);

  /* A mapping can end at a boundary by chance.  In that case FRONT can
     include nearly a whole huge page of data.  Do not count more padding
     than mmap_place allows for this size.  */
  if (whole != 0 && front > ALIGN_UP (mmap_room (whole), pagesize))
    whole = 0;

  /* No need to remap if the number of pages does not change, or if malloc
     would map as many for the new size, apart from those in front.  */
  if (total_size == new_size
      || (!is_hp && whole != 0 && new_size <= total_size
	  && whole == total_size - front && mmap_gets_huge ()))
    return p;

  cp = (char *) __mremap ((char *) block, total_size, new_size,
                          MREMAP_MAYMOVE);

  if (cp == MAP_FAILED)
    return NULL;

  /* mremap preserves the region's flags - this means that if the old chunk
     was marked with MADV_HUGEPAGE, the new chunk will retain that.  */
  if (total_size < mp_.thp_pagesize)
    madvise_thp (cp, new_size);

  p = mmap_set_chunk ((uintptr_t) cp, new_size, offset, is_hp);

  INTERNAL_SIZE_T new;
  new = atomic_fetch_add_relaxed (&mp_.mmapped_mem, new_size - total_size)
        + new_size - total_size;
  atomic_max (&mp_.max_mmapped_mem, new);
  return p;
}
#endif /* HAVE_MREMAP */

/*------------------------ Public wrappers. --------------------------------*/

#if USE_TCACHE

/* We overlay this structure on the user-data portion of a chunk when
   the chunk is stored in the per-thread cache.  */
typedef struct tcache_entry
{
  struct tcache_entry *next;
  /* This field exists to detect double frees.  */
  uintptr_t key;
} tcache_entry;

/* There is one of these for each thread, which contains the
   per-thread cache (hence "tcache_perthread_struct").  Keeping
   overall size low is mildly important.  The 'entries' field is linked list of
   free blocks, while 'num_slots' contains the number of free blocks that can
   be added.  Each bin may allow a different maximum number of free blocks,
   and can be disabled by initializing 'num_slots' to zero.  */
typedef struct tcache_perthread_struct
{
  uint16_t num_slots[TCACHE_MAX_BINS];
  tcache_entry *entries[TCACHE_MAX_BINS];
} tcache_perthread_struct;

static const union
{
  struct tcache_perthread_struct inactive;
  struct
  {
    char pad;
    struct tcache_perthread_struct disabled;
  };
} __tcache_dummy;

/* TCACHE is never NULL; it's either "live" or points to one of the
   above dummy entries.  The dummy entries are all zero so act like an
   empty/unusable tcache.  */
static __thread tcache_perthread_struct *tcache =
  (tcache_perthread_struct *) &__tcache_dummy.inactive;

/* This is the default, and means "check to see if a real tcache
   should be allocated."  */
static __always_inline bool
tcache_inactive (void)
{
  return (tcache == &__tcache_dummy.inactive);
}

/* This means "the user has disabled the tcache but we have to point
   to something."  */
static __always_inline bool
tcache_disabled (void)
{
  return (tcache == &__tcache_dummy.disabled);
}

/* This means the tcache is active.  */
static __always_inline bool
tcache_enabled (void)
{
  return (! tcache_inactive () && ! tcache_disabled ());
}

/* Sets the tcache to DISABLED state.  */
static __always_inline void
tcache_set_disabled (void)
{
  tcache = (tcache_perthread_struct *) &__tcache_dummy.disabled;
}

/* Process-wide key to try and catch a double-free in the same thread.  */
static uintptr_t tcache_key;

/* The value of tcache_key does not really have to be a cryptographically
   secure random number.  It only needs to be arbitrary enough so that it does
   not collide with values present in applications.  If a collision does happen
   consistently enough, it could cause a degradation in performance since the
   entire list is checked to check if the block indeed has been freed the
   second time.  The odds of this happening are exceedingly low though, about 1
   in 2^wordsize.  There is probably a higher chance of the performance
   degradation being due to a double free where the first free happened in a
   different thread; that's a case this check does not cover.  */
static void
tcache_key_initialize (void)
{
  /* We need to use the _nostatus version here, see BZ 29624.  */
  if (__getrandom_nocancel_nostatus_direct (&tcache_key, sizeof(tcache_key),
					    GRND_NONBLOCK)
      != sizeof (tcache_key))
    tcache_key = 0;

  /* We need tcache_key to be non-zero (otherwise tcache_double_free_verify's
     clearing of e->key would go unnoticed and it would loop getting called
     through __libc_free), and we want tcache_key not to be a
     commonly-occurring value in memory, so ensure a minimum amount of one and
     zero bits.  */
  int minimum_bits = __WORDSIZE / 4;
  int maximum_bits = __WORDSIZE - minimum_bits;

  while (tcache_key <= 0x1000000
      || tcache_key >= ((uintptr_t) ULONG_MAX) - 0x1000000
      || stdc_count_ones (tcache_key) < minimum_bits
      || stdc_count_ones (tcache_key) > maximum_bits)
    {
      tcache_key = random_bits ();
#if __WORDSIZE == 64
      tcache_key = (tcache_key << 32) | random_bits ();
#endif
    }
}

static __always_inline size_t
large_csize2tidx(size_t nb)
{
  size_t idx = stdc_bit_width (nb) - stdc_bit_width (MAX_TCACHE_SMALL_SIZE);
  return idx + TCACHE_SMALL_BINS;
}

/* Caller must ensure that we know tc_idx is valid and there's room
   for more chunks.  */
static __always_inline void
tcache_put_n (mchunkptr chunk, size_t tc_idx, tcache_entry **ep, bool mangled)
{
  tcache_entry *e = (tcache_entry *) chunk2mem (chunk);

  /* Mark this chunk as "in the tcache" so the test in __libc_free will
     detect a double free.  */
  e->key = tcache_key;

  if (!mangled)
    {
      e->next = PROTECT_PTR (&e->next, *ep);
      *ep = e;
    }
  else
    {
      e->next = PROTECT_PTR (&e->next, REVEAL_PTR (*ep));
      *ep = PROTECT_PTR (ep, e);
    }
  --(tcache->num_slots[tc_idx]);
}

/* Caller must ensure that we know tc_idx is valid and there's
   available chunks to remove.  Removes chunk from the middle of the
   list.  */
static __always_inline void *
tcache_get_n (size_t tc_idx, tcache_entry **ep, bool mangled)
{
  tcache_entry *e;
  if (!mangled)
    e = *ep;
  else
    e = REVEAL_PTR (*ep);

  if (__glibc_unlikely (misaligned_mem (e)))
    malloc_printerr ("malloc(): unaligned tcache chunk detected");

  if (!mangled)
    *ep = REVEAL_PTR (e->next);
  else
    *ep = PROTECT_PTR (ep, REVEAL_PTR (e->next));

  ++(tcache->num_slots[tc_idx]);
  e->key = 0;
  return (void *) e;
}

static __always_inline void
tcache_put (mchunkptr chunk, size_t tc_idx)
{
  tcache_put_n (chunk, tc_idx, &tcache->entries[tc_idx], false);
}

/* Like the above, but removes from the head of the list.  */
static __always_inline void *
tcache_get (size_t tc_idx)
{
  return tcache_get_n (tc_idx, &tcache->entries[tc_idx], false);
}

static __always_inline tcache_entry **
tcache_location_large (size_t nb, size_t tc_idx,
		       bool *mangled, tcache_entry **demangled_ptr)
{
  tcache_entry **tep = &(tcache->entries[tc_idx]);
  tcache_entry *te = *tep;
  while (te != NULL
         && __glibc_unlikely (chunksize (mem2chunk (te)) < nb))
    {
      tep = & (te->next);
      te = REVEAL_PTR (te->next);
      *mangled = true;
    }

  *demangled_ptr = te;
  return tep;
}

static __always_inline void
tcache_put_large (mchunkptr chunk, size_t tc_idx)
{
  tcache_entry **entry;
  bool mangled = false;
  tcache_entry *te;
  entry = tcache_location_large (chunksize (chunk), tc_idx, &mangled, &te);

  return tcache_put_n (chunk, tc_idx, entry, mangled);
}

static __always_inline void *
tcache_get_large (size_t tc_idx, size_t nb)
{
  tcache_entry **entry;
  bool mangled = false;
  tcache_entry *te;
  entry = tcache_location_large (nb, tc_idx, &mangled, &te);

  if (te == NULL || nb != chunksize (mem2chunk (te)))
    return NULL;

  return tcache_get_n (tc_idx, entry, mangled);
}

static void tcache_init (mstate av);

static __always_inline void *
tcache_get_align (size_t nb, size_t alignment)
{
  if (nb < mp_.tcache_max_bytes)
    {
      size_t tc_idx = csize2tidx (nb);
      if (__glibc_unlikely (tc_idx >= TCACHE_SMALL_BINS))
        tc_idx = large_csize2tidx (nb);

      /* The tcache itself isn't encoded, but the chain is.  */
      tcache_entry **tep = & tcache->entries[tc_idx];
      tcache_entry *te = *tep;
      bool mangled = false;
      size_t csize = 0;

      while (te != NULL
	     && ((csize = chunksize (mem2chunk (te))) < nb
		 || (csize == nb
	             && !PTR_IS_ALIGNED (te, alignment))))
        {
          tep = & (te->next);
          te = REVEAL_PTR (te->next);
          mangled = true;
        }

      if (te != NULL
	  && csize == nb
	  && PTR_IS_ALIGNED (te, alignment))
	return tcache_get_n (tc_idx, tep, mangled);
    }
  return NULL;
}

/* Verify if the suspicious tcache_entry is double free.
   It's not expected to execute very often, mark it as noinline.  */
static __attribute__ ((noinline)) void
tcache_double_free_verify (tcache_entry *e)
{
  tcache_entry *tmp;
  for (size_t tc_idx = 0; tc_idx < TCACHE_MAX_BINS; ++tc_idx)
    {
      size_t cnt = 0;
      LIBC_PROBE (memory_tcache_double_free, 2, e, tc_idx);
      for (tmp = tcache->entries[tc_idx];
	   tmp;
	   tmp = REVEAL_PTR (tmp->next), ++cnt)
	{
	  if (cnt >= mp_.tcache_count)
	    malloc_printerr ("free(): too many chunks detected in tcache");
	  if (__glibc_unlikely (misaligned_mem (tmp)))
	    malloc_printerr ("free(): unaligned chunk detected in tcache 2");
	  if (tmp == e)
	    malloc_printerr ("free(): double free detected in tcache 2");
	}
    }
  /* No double free detected - it might be in a tcache of another thread,
     or user data that happens to match the key.  Since we are not sure,
     clear the key and retry freeing it.  */
  e->key = 0;
  __libc_free (e);
}

static void
tcache_thread_shutdown (void)
{
  int i;
  mchunkptr p;
  tcache_perthread_struct *tcache_tmp = tcache;
  int need_free = tcache_enabled ();

  /* Disable the tcache and prevent it from being reinitialized.  */
  tcache_set_disabled ();
  if (! need_free)
    return;

  /* Free all of the entries and the tcache itself back to the arena
     heap for coalescing.  */
  for (i = 0; i < TCACHE_MAX_BINS; ++i)
    {
      while (tcache_tmp->entries[i])
	{
	  tcache_entry *e = tcache_tmp->entries[i];
	  if (__glibc_unlikely (misaligned_mem (e)))
	    malloc_printerr ("tcache_thread_shutdown(): "
			     "unaligned tcache chunk detected");
	  tcache_tmp->entries[i] = REVEAL_PTR (e->next);
	  e->key = 0;
	  p = mem2chunk (e);
	  _int_free_chunk (arena_for_chunk (p), p, chunksize (p));
	}
    }

  p = mem2chunk (tcache_tmp);
  _int_free_chunk (arena_for_chunk (p), p, chunksize (p));
}

/* Initialize tcache.  In the rare case there isn't any memory available,
   later calls will retry initialization.  */
static void
tcache_init (mstate av)
{
  /* Set this unconditionally to avoid infinite loops.  */
  tcache_set_disabled ();
  if (mp_.tcache_count == 0)
    return;

  size_t bytes = sizeof (tcache_perthread_struct);
  if (av)
    tcache =
      (tcache_perthread_struct *) _int_malloc (av, bytes);
  else
    tcache = (tcache_perthread_struct *) __libc_malloc2 (bytes);

  if (tcache == NULL)
    {
      /* If the allocation failed, don't try again.  */
      tcache_set_disabled ();
    }
  else
    {
      memset (tcache, 0, bytes);
      for (int i = 0; i < TCACHE_MAX_BINS; i++)
	tcache->num_slots[i] = mp_.tcache_count;
    }
}

#else  /* !USE_TCACHE */

static void
tcache_thread_shutdown (void)
{
  /* Nothing to do if there is no thread cache.  */
}

#endif /* !USE_TCACHE  */

#if IS_IN (libc)

static void * __attribute_noinline__
__libc_malloc2 (size_t bytes)
{
  mstate ar_ptr;
  void *victim;

  if (SINGLE_THREAD_P)
    {
      victim = _int_malloc (&main_arena, bytes);
      assert (!victim || chunk_is_mmapped (mem2chunk (victim)) ||
	      &main_arena == arena_for_chunk (mem2chunk (victim)));
      return victim;
    }

  arena_get (ar_ptr, bytes);

  victim = _int_malloc (ar_ptr, bytes);
  /* Retry with another arena only if we were able to find a usable arena
     before.  */
  if (!victim && ar_ptr != NULL)
    {
      LIBC_PROBE (memory_malloc_retry, 1, bytes);
      ar_ptr = arena_get_retry (ar_ptr, bytes);
      victim = _int_malloc (ar_ptr, bytes);
    }

  if (ar_ptr != NULL)
    __libc_lock_unlock (ar_ptr->mutex);

  assert (!victim || chunk_is_mmapped (mem2chunk (victim)) ||
          ar_ptr == arena_for_chunk (mem2chunk (victim)));
  return victim;
}

void *
__libc_malloc (size_t bytes)
{
#if USE_TCACHE
  size_t nb = checked_request2size (bytes);

  if (nb < mp_.tcache_max_bytes)
    {
      size_t tc_idx = csize2tidx (nb);

      if (__glibc_likely (tc_idx < TCACHE_SMALL_BINS))
        {
	  if (tcache->entries[tc_idx] != NULL)
	    return tcache_get (tc_idx);
	}
      else
        {
	  tc_idx = large_csize2tidx (nb);
	  void *victim = tcache_get_large (tc_idx, nb);
	  if (victim != NULL)
	    return victim;
	}
    }
#endif

  return __libc_malloc2 (bytes);
}
libc_hidden_def (__libc_malloc)

static void __attribute_noinline__
tcache_free_init (void *mem)
{
  int err = errno;
  tcache_init (NULL);
  __set_errno (err);
  __libc_free (mem);
}

void
__libc_free (void *mem)
{
  mchunkptr p;                          /* chunk corresponding to mem */

  if (mem == NULL)                              /* free(0) has no effect */
    return;

  p = mem2chunk (mem);

  INTERNAL_SIZE_T size = chunksize (p);

  if (__glibc_unlikely (misaligned_chunk (p)))
    return malloc_printerr_tail ("free(): invalid pointer");

#if USE_TCACHE
  /* After shrinking a mapped block the chunk may be small only because
     part of its first page precedes it.  Charge that space to the cache
     limit, just as for a mapping starting at the chunk.  */
  if (__glibc_likely (size < mp_.tcache_max_bytes)
      && (!chunk_is_mmapped (p)
	  || size + mmap_base_offset (p) < mp_.tcache_max_bytes))
    {
      /* Check to see if it's already in the tcache.  */
      tcache_entry *e = (tcache_entry *) chunk2mem (p);

      /* Check for double free - verify if the key matches.  */
      if (__glibc_unlikely (e->key == tcache_key))
        return tcache_double_free_verify (e);

      size_t tc_idx = csize2tidx (size);
      if (__glibc_likely (tc_idx < TCACHE_SMALL_BINS))
	{
          if (__glibc_likely (tcache->num_slots[tc_idx] != 0))
	    return tcache_put (p, tc_idx);
	}
      else
	{
	  tc_idx = large_csize2tidx (size);
	  if (size >= MINSIZE
              && __glibc_likely (tcache->num_slots[tc_idx] != 0))
	    return tcache_put_large (p, tc_idx);
	}

      if (__glibc_unlikely (tcache_inactive ()))
	return tcache_free_init (mem);
    }
#endif

  /* Check size >= MINSIZE and p + size does not overflow.  */
  if (__glibc_unlikely (INT_ADD_OVERFLOW ((uintptr_t) p,
					  size - MINSIZE)))
    return malloc_printerr_tail ("free(): invalid size");

  _int_free_chunk (arena_for_chunk (p), p, size);
}
libc_hidden_def (__libc_free)

void *
__libc_realloc (void *oldmem, size_t bytes)
{
  mstate ar_ptr;
  INTERNAL_SIZE_T nb;         /* padded request size */

  void *newp;             /* chunk to return */

  /* realloc of null is supposed to be same as malloc */
  if (oldmem == NULL)
    return __libc_malloc (bytes);

#if REALLOC_ZERO_BYTES_FREES
  if (bytes == 0)
    {
      __libc_free (oldmem); return NULL;
    }
#endif

  /* chunk corresponding to oldmem */
  const mchunkptr oldp = mem2chunk (oldmem);

  /* Return the chunk as is if the request grows within usable bytes, typically
     into the alignment padding.  We want to avoid reusing the block for
     shrinkages because it ends up unnecessarily fragmenting the address space.
     This is also why the heuristic misses alignment padding for THP for
     now.  */
  size_t usable = musable (oldmem);
  if (bytes <= usable)
    {
      size_t difference = usable - bytes;
      if ((unsigned long) difference < 2 * sizeof (INTERNAL_SIZE_T))
	return oldmem;
    }

  /* its size */
  const INTERNAL_SIZE_T oldsize = chunksize (oldp);

  /* Little security check which won't hurt performance: the allocator
     never wraps around at the end of the address space.  Therefore
     we can exclude some size values which might appear here by
     accident or by "design" from some intruder.  */
  if (__glibc_unlikely ((uintptr_t) oldp > (uintptr_t) -oldsize
                        || misaligned_chunk (oldp)))
      malloc_printerr ("realloc(): invalid pointer");

  if (bytes > PTRDIFF_MAX)
    {
      __set_errno (ENOMEM);
      return NULL;
    }
  nb = checked_request2size (bytes);

  if (chunk_is_mmapped (oldp))
    {
      void *newmem;

#if HAVE_MREMAP
      newp = mremap_chunk (oldp, nb);
      if (newp)
	return chunk2mem (newp);
#endif
      /* Return if shrinking and mremap was unsuccessful.  */
      if (bytes <= usable)
	return oldmem;

      /* Must alloc, copy, free. */
      newmem = __libc_malloc (bytes);
      if (newmem == NULL)
        return NULL;              /* propagate failure */

      memcpy (newmem, oldmem, usable);
      munmap_chunk (oldp);
      return newmem;
    }

  ar_ptr = arena_for_chunk (oldp);

  if (SINGLE_THREAD_P)
    {
      newp = _int_realloc (ar_ptr, oldp, oldsize, nb);
      assert (!newp || chunk_is_mmapped (mem2chunk (newp)) ||
	      ar_ptr == arena_for_chunk (mem2chunk (newp)));

      return newp;
    }

  __libc_lock_lock (ar_ptr->mutex);

  newp = _int_realloc (ar_ptr, oldp, oldsize, nb);

  __libc_lock_unlock (ar_ptr->mutex);
  assert (!newp || chunk_is_mmapped (mem2chunk (newp)) ||
          ar_ptr == arena_for_chunk (mem2chunk (newp)));

  if (newp == NULL)
    {
      /* Try harder to allocate memory in other arenas.  */
      LIBC_PROBE (memory_realloc_retry, 2, bytes, oldmem);
      newp = __libc_malloc (bytes);
      if (newp != NULL)
        {
	  memcpy (newp, oldmem, memsize (oldp));
	  _int_free_chunk (ar_ptr, oldp, chunksize (oldp));
        }
    }

  return newp;
}
libc_hidden_def (__libc_realloc)

void *
__libc_memalign (size_t alignment, size_t bytes)
{
  /* Round the alignment up to a power of 2.  Reject alignments that overflow
     when rounded up.  Zero alignment is handled by _mid_memalign.  */
  if (__glibc_unlikely (!powerof2 (alignment)))
    {
      if (alignment > SIZE_MAX / 2 + 1)
	{
	  __set_errno (EINVAL);
	  return NULL;
	}

      alignment = stdc_bit_ceil (alignment);
    }

  return _mid_memalign (alignment, bytes);
}
libc_hidden_def (__libc_memalign)

/* For ISO C17.  */
void *
weak_function
aligned_alloc (size_t alignment, size_t bytes)
{
/* Starting with ISO C17 the standard requires an error for alignments
   that are not supported.  Only integral powers of 2 are valid.  */
  if (!stdc_has_single_bit (alignment))
    {
      __set_errno (EINVAL);
      return NULL;
    }

  return _mid_memalign (alignment, bytes);
}

/* For ISO C23.  */
void
weak_function
free_sized (void *ptr, __attribute_maybe_unused__ size_t size)
{
  /* We do not perform validation that size is the same as the original
     requested size at this time. We leave that to the sanitizers.  We
     simply forward to `free`.  This allows existing malloc replacements
     to continue to work.  */

  free (ptr);
}

/* For ISO C23.  */
void
weak_function
free_aligned_sized (void *ptr, __attribute_maybe_unused__ size_t alignment,
                    __attribute_maybe_unused__ size_t size)
{
  /* We do not perform validation that size and alignment is the same as
     the original requested size and alignment at this time.  We leave that
     to the sanitizers.  We simply forward to `free`.  This allows existing
     malloc replacements to continue to work.  */

  free (ptr);
}

static void *
_mid_memalign (size_t alignment, size_t bytes)
{
  mstate ar_ptr;
  void *p;

  /* If we need less alignment than we give anyway, just relay to malloc.  */
  if (alignment <= MALLOC_ALIGNMENT)
    return __libc_malloc (bytes);

#if USE_TCACHE
  void *victim = tcache_get_align (checked_request2size (bytes), alignment);
  if (victim != NULL)
    return victim;
#endif

  if (SINGLE_THREAD_P)
    {
      p = _int_memalign (&main_arena, alignment, bytes);
      assert (!p || chunk_is_mmapped (mem2chunk (p)) ||
	      &main_arena == arena_for_chunk (mem2chunk (p)));
      return p;
    }

  arena_get (ar_ptr, bytes + alignment + MINSIZE);

  p = _int_memalign (ar_ptr, alignment, bytes);
  if (!p && ar_ptr != NULL)
    {
      LIBC_PROBE (memory_memalign_retry, 2, bytes, alignment);
      ar_ptr = arena_get_retry (ar_ptr, bytes);
      p = _int_memalign (ar_ptr, alignment, bytes);
    }

  if (ar_ptr != NULL)
    __libc_lock_unlock (ar_ptr->mutex);

  assert (!p || chunk_is_mmapped (mem2chunk (p)) ||
          ar_ptr == arena_for_chunk (mem2chunk (p)));
  return p;
}

void *
__libc_valloc (size_t bytes)
{
  return _mid_memalign (GLRO (dl_pagesize), bytes);
}

void *
__libc_pvalloc (size_t bytes)
{
  size_t pagesize = GLRO (dl_pagesize);
  size_t rounded_bytes;
  /* ALIGN_UP with overflow check.  */
  if (__glibc_unlikely (__builtin_add_overflow (bytes,
						pagesize - 1,
						&rounded_bytes)))
    {
      __set_errno (ENOMEM);
      return NULL;
    }

  return _mid_memalign (pagesize, rounded_bytes & -pagesize);
}

static void * __attribute_noinline__
__libc_calloc2 (size_t sz)
{
  mstate av;
  mchunkptr oldtop, p;
  INTERNAL_SIZE_T oldtopsize, csz;
  void *mem;

  if (SINGLE_THREAD_P)
    av = &main_arena;
  else
    arena_get (av, sz);

  if (av)
    {
      /* Check if we hand out the top chunk, in which case there may be no
	 need to clear. */
#if MORECORE_CLEARS
      oldtop = top (av);
      oldtopsize = chunksize (top (av));
# if MORECORE_CLEARS < 2
      /* Only newly allocated memory is guaranteed to be cleared.  */
      if (av == &main_arena &&
	  oldtopsize < mp_.sbrk_base + av->max_system_mem - (char *) oldtop)
	oldtopsize = (mp_.sbrk_base + av->max_system_mem - (char *) oldtop);
# endif
      if (av != &main_arena)
	{
	  heap_info *heap = heap_for_ptr (oldtop);
	  if (oldtopsize < (char *) heap + heap->used_size - (char *) oldtop)
	    oldtopsize = (char *) heap + heap->used_size - (char *) oldtop;
	}
#endif
    }
  else
    {
      /* No usable arenas.  */
      oldtop = NULL;
      oldtopsize = 0;
    }
  mem = _int_malloc (av, sz);

  assert (!mem || chunk_is_mmapped (mem2chunk (mem)) ||
          av == arena_for_chunk (mem2chunk (mem)));

  if (!SINGLE_THREAD_P)
    {
      if (mem == NULL && av != NULL)
	{
	  LIBC_PROBE (memory_calloc_retry, 1, sz);
	  av = arena_get_retry (av, sz);
	  mem = _int_malloc (av, sz);
	}

      if (av != NULL)
	__libc_lock_unlock (av->mutex);
    }

  /* Allocation failed even after a retry.  */
  if (mem == NULL)
    return NULL;

  p = mem2chunk (mem);

  csz = chunksize (p);

  /* Two optional cases in which clearing not necessary */
  if (chunk_is_mmapped (p))
    {
      if (__glibc_unlikely (perturb_byte))
        return memset (mem, 0, sz);

      return mem;
    }

#if MORECORE_CLEARS
  if (perturb_byte == 0 && (p == oldtop && csz > oldtopsize))
    {
      /* clear only the bytes from non-freshly-sbrked memory */
      csz = oldtopsize;
    }
#endif

  return clear_memory (mem, csz - SIZE_SZ);
}

void *
__libc_calloc (size_t n, size_t elem_size)
{
  size_t bytes;

  if (__glibc_unlikely (__builtin_mul_overflow (n, elem_size, &bytes)))
    {
       __set_errno (ENOMEM);
       return NULL;
    }

#if USE_TCACHE
  size_t nb = checked_request2size (bytes);

  if (nb < mp_.tcache_max_bytes)
    {
      size_t tc_idx = csize2tidx (nb);

      if (__glibc_likely (tc_idx < TCACHE_SMALL_BINS))
	{
	  if (tcache->entries[tc_idx] != NULL)
	    return clear_memory (tcache_get (tc_idx), tidx2usize (tc_idx));
	}
      else
	{
	  tc_idx = large_csize2tidx (nb);
	  void *mem = tcache_get_large (tc_idx, nb);
	  if (mem != NULL)
	    return memset (mem, 0, memsize (mem2chunk (mem)));
	}
    }
#endif
  return __libc_calloc2 (bytes);
}
#endif /* IS_IN (libc) */

/*
   ------------------------------ malloc ------------------------------
 */

/* Memory of the trees of AV up to END is used now.  */
static void
line_use (mstate av, uintptr_t end)
{
  av->line_high = MAX (av->line_high, end);
  if (end > av->line)
    line_set (av, ALIGN_UP (end, LINE_STEP));
}

/* Record the use of the small chunks that were taken from the start of P,
   the free chunk that line_outside returns, since the last time.  */
static void
line_use_cut (mstate av, mchunkptr p)
{
  if ((uintptr_t) p != av->line_cut)
    {
      av->line_cut = (uintptr_t) p;
      line_use (av, av->line_cut);
    }
}

/* Return a chunk of NB bytes from the start of N, a chunk in the trees of AV
   that has as many.  */
static mchunkptr __attribute_noinline__
line_take (mstate av, struct line_node *n, INTERNAL_SIZE_T nb)
{
  mchunkptr victim = &n->chunk;
  INTERNAL_SIZE_T size = chunksize (victim);
  INTERNAL_SIZE_T rest_size = size - nb;

  if (__glibc_unlikely (size != prev_size (chunk_at_offset (victim, size))))
    malloc_printerr ("corrupted size vs. prev_size");
  line_use (av, (uintptr_t) victim + nb);
  if (rest_size < MINSIZE)
    {
      unlink_chunk (av, victim);
      set_inuse_bit_at_offset (victim, size);
      if (av != &main_arena)
	set_non_main_arena (victim);
      check_malloced_chunk (av, victim, nb);
      return victim;
    }

  mchunkptr rest = chunk_at_offset (victim, nb);
  /* Small requests continue with the rest, as with one from a bin.  */
  bool move = rest_size >= TRIM_MIN_SIZE && !in_smallbin_range (nb);
  if (!move)
    {
      /* The rest is what line_outside returns.  If it is smaller, there can be
	 another such chunk, from before, when small.c takes memory.  */
      if (rest_size >= TRIM_MIN_SIZE)
	{
	  av->line_rest = n->released;
	  av->line_cut = (uintptr_t) rest;
	}
      unlink_chunk (av, victim);
    }
  set_head (victim, nb | PREV_INUSE | (av != &main_arena ? NON_MAIN_ARENA : 0));
  set_head (rest, rest_size | PREV_INUSE);
  set_foot (rest, rest_size);
  if (move)
    line_move (av, n, rest, rest_size);
  else
    {
      mchunkptr bck = unsorted_chunks (av);
      mchunkptr fwd = bck->fd;
      if (__glibc_unlikely (fwd->bk != bck))
	malloc_printerr ("malloc(): corrupted unsorted chunks");
      rest->bk = bck;
      rest->fd = fwd;
      bck->fd = rest;
      fwd->bk = rest;
      if (in_smallbin_range (nb))
	av->last_remainder = rest;
      if (!in_smallbin_range (rest_size))
	{
	  rest->fd_nextsize = NULL;
	  rest->bk_nextsize = NULL;
	}
    }
  check_malloced_chunk (av, victim, nb);
  return victim;
}

/* Return a chunk of NB bytes from the trees of AV, which have one.  */
static mchunkptr
line_malloc (mstate av, INTERNAL_SIZE_T nb)
{
  return line_take (av, line_find (av, nb), nb);
}

static void *
_int_malloc (mstate av, size_t bytes)
{
  INTERNAL_SIZE_T nb;               /* normalized request size */
  unsigned int idx;                 /* associated bin index */
  mbinptr bin;                      /* associated bin */

  mchunkptr victim;                 /* inspected/selected chunk */
  INTERNAL_SIZE_T size;             /* its size */
  int victim_index;                 /* its bin index */

  mchunkptr remainder;              /* remainder from a split */
  unsigned long remainder_size;     /* its size */

  unsigned int block;               /* bit map traverser */
  unsigned int bit;                 /* bit map traverser */
  unsigned int map;                 /* current word of binmap */

  mchunkptr fwd;                    /* misc temp for linking */
  mchunkptr bck;                    /* misc temp for linking */

  /*
     Convert request size to internal form by adding SIZE_SZ bytes
     overhead plus possibly more to obtain necessary alignment and/or
     to obtain a size of at least MINSIZE, the smallest allocatable
     size. Also, checked_request2size returns false for request sizes
     that are so large that they wrap around zero when padded and
     aligned.
   */

  if (bytes > PTRDIFF_MAX)
    {
      __set_errno (ENOMEM);
      return NULL;
    }
  nb = checked_request2size (bytes);

  /* There are no usable arenas.  Fall back to sysmalloc to get a chunk from
     mmap.  */
  if (__glibc_unlikely (av == NULL))
    {
      void *p = sysmalloc (nb, av);
      if (p != NULL)
	alloc_perturb (p, bytes);
      return p;
    }

  /*
     If a small request, check regular bin.  Since these "smallbins"
     hold one size each, no searching within bins is necessary.
     (For a large request, we need to wait until unsorted chunks are
     processed to find best fit. But for small ones, fits are exact
     anyway, so we can check now, which is faster.)
   */

  if (in_smallbin_range (nb))
    {
      idx = smallbin_index (nb);
      bin = bin_at (av, idx);

      if ((victim = last (bin)) != bin)
        {
          bck = victim->bk;
	  if (__glibc_unlikely (bck->fd != victim))
	    malloc_printerr ("malloc(): smallbin double linked list corrupted");
          set_inuse_bit_at_offset (victim, nb);
          bin->bk = bck;
          bck->fd = bin;

          if (av != &main_arena)
	    set_non_main_arena (victim);
          check_malloced_chunk (av, victim, nb);
#if USE_TCACHE
	  /* While we're here, if we see other chunks of the same size,
	     stash them in the tcache.  */
	  size_t tc_idx = csize2tidx (nb);
	  if (tc_idx < mp_.tcache_small_bins)
	    {
	      mchunkptr tc_victim;

	      if (__glibc_unlikely (tcache_inactive ()))
		tcache_init (av);

	      /* While bin not empty and tcache not full, copy chunks over.  */
	      while (tcache->num_slots[tc_idx] != 0
		     && (tc_victim = last (bin)) != bin)
		{
		  if (tc_victim != NULL)
		    {
		      bck = tc_victim->bk;
		      set_inuse_bit_at_offset (tc_victim, nb);
		      if (av != &main_arena)
			set_non_main_arena (tc_victim);
		      bin->bk = bck;
		      bck->fd = bin;

		      tcache_put (tc_victim, tc_idx);
	            }
		}
	    }
#endif
          void *p = chunk2mem (victim);
          alloc_perturb (p, bytes);
          return p;
        }
    }

  else
    {
      idx = largebin_index (nb);
    }

  /*
     Process recently freed or remaindered chunks, taking one only if
     it is exact fit, or, if this a small request, the chunk is remainder from
     the most recent non-exact fit.  Place other traversed chunks in
     bins.  Note that this step is the only place in any routine where
     chunks are placed in bins.
   */

    {
      int iters = 0;
      while ((victim = unsorted_chunks (av)->bk) != unsorted_chunks (av))
        {
          bck = victim->bk;
          size = chunksize (victim);
          mchunkptr next = chunk_at_offset (victim, size);

          if (__glibc_unlikely (size <= CHUNK_HDR_SZ)
              || __glibc_unlikely (size > av->system_mem))
            malloc_printerr ("malloc(): invalid size (unsorted)");
          if (__glibc_unlikely (chunksize_nomask (next) < CHUNK_HDR_SZ)
              || __glibc_unlikely (chunksize_nomask (next) > av->system_mem))
            malloc_printerr ("malloc(): invalid next size (unsorted)");
          if (__glibc_unlikely ((prev_size (next) & ~(SIZE_BITS)) != size))
            malloc_printerr ("malloc(): mismatching next->prev_size (unsorted)");
          if (__glibc_unlikely (bck->fd != victim)
              || __glibc_unlikely (victim->fd != unsorted_chunks (av)))
            malloc_printerr ("malloc(): unsorted double linked list corrupted");
          if (__glibc_unlikely (prev_inuse (next)))
            malloc_printerr ("malloc(): invalid next->prev_inuse (unsorted)");

          /*
             If a small request, try to use last remainder if it is the
             only chunk in unsorted bin.  This helps promote locality for
             runs of consecutive small requests. This is the only
             exception to best-fit, and applies only when there is
             no exact fit for a small chunk.
           */

          if (in_smallbin_range (nb) &&
              bck == unsorted_chunks (av) &&
              victim == av->last_remainder &&
              (unsigned long) (size) > (unsigned long) (nb + MINSIZE))
            {
              if (__glibc_unlikely (size >= TRIM_MIN_SIZE && trim_enabled ()))
                trim_note_alloc (av, victim, size, nb);

              /* split and reattach remainder */
              remainder_size = size - nb;
              remainder = chunk_at_offset (victim, nb);
              unsorted_chunks (av)->bk = unsorted_chunks (av)->fd = remainder;
              av->last_remainder = remainder;
              remainder->bk = remainder->fd = unsorted_chunks (av);
              if (!in_smallbin_range (remainder_size))
                {
                  remainder->fd_nextsize = NULL;
                  remainder->bk_nextsize = NULL;
                }

              set_head (victim, nb | PREV_INUSE |
                        (av != &main_arena ? NON_MAIN_ARENA : 0));
              set_head (remainder, remainder_size | PREV_INUSE);
              set_foot (remainder, remainder_size);

              check_malloced_chunk (av, victim, nb);
              void *p = chunk2mem (victim);
              alloc_perturb (p, bytes);
              return p;
            }

          /* remove from unsorted list */
          unsorted_chunks (av)->bk = bck;
          bck->fd = unsorted_chunks (av);

          /* Take now instead of binning if exact fit */

          if (size == nb)
            {
              if (__glibc_unlikely (size >= TRIM_MIN_SIZE && trim_enabled ()))
                trim_note_alloc (av, victim, size, nb);
              if (size >= TRIM_MIN_SIZE && line_enabled ())
                line_use (av, (uintptr_t) victim + size);

              set_inuse_bit_at_offset (victim, size);
              if (av != &main_arena)
		set_non_main_arena (victim);
              check_malloced_chunk (av, victim, nb);
              void *p = chunk2mem (victim);
              alloc_perturb (p, bytes);
              return p;
            }

          if (size >= TRIM_MIN_SIZE && line_enabled ())
            {
              line_use_cut (av, victim);
              line_insert (av, victim,
			   MAX (av->line_rest, (uintptr_t) victim));
              if (++iters >= 10000)
                break;
              continue;
            }

          /* Place chunk in bin.  Only splitting can put
             small chunks into the unsorted bin. */
          if (__glibc_unlikely (in_smallbin_range (size)))
            {
              victim_index = smallbin_index (size);
              bck = bin_at (av, victim_index);
              fwd = bck->fd;
            }
          else
            {
              victim_index = largebin_index (size);
              bck = bin_at (av, victim_index);
              fwd = bck->fd;

              /* maintain large bins in sorted order */
              if (fwd != bck)
                {
                  /* Or with inuse bit to speed comparisons */
                  size |= PREV_INUSE;
                  /* if smaller than smallest, bypass loop below */
                  assert (chunk_main_arena (bck->bk));
                  if ((unsigned long) (size)
		      < (unsigned long) chunksize_nomask (bck->bk))
                    {
                      fwd = bck;
                      bck = bck->bk;

                      if (__glibc_unlikely (fwd->fd->bk_nextsize->fd_nextsize != fwd->fd))
                        malloc_printerr ("malloc(): largebin double linked list corrupted (nextsize)");

                      victim->fd_nextsize = fwd->fd;
                      victim->bk_nextsize = fwd->fd->bk_nextsize;
                      fwd->fd->bk_nextsize = victim->bk_nextsize->fd_nextsize = victim;
                    }
                  else
                    {
                      assert (chunk_main_arena (fwd));
                      while ((unsigned long) size < chunksize_nomask (fwd))
                        {
                          fwd = fwd->fd_nextsize;
			  assert (chunk_main_arena (fwd));
                        }

                      if ((unsigned long) size
			  == (unsigned long) chunksize_nomask (fwd))
                        /* Always insert in the second position.  */
                        fwd = fwd->fd;
                      else
                        {
                          victim->fd_nextsize = fwd;
                          victim->bk_nextsize = fwd->bk_nextsize;
                          if (__glibc_unlikely (fwd->bk_nextsize->fd_nextsize != fwd))
                            malloc_printerr ("malloc(): largebin double linked list corrupted (nextsize)");
                          fwd->bk_nextsize = victim;
                          victim->bk_nextsize->fd_nextsize = victim;
                        }
                      bck = fwd->bk;
                      if (bck->fd != fwd)
                        malloc_printerr ("malloc(): largebin double linked list corrupted (bk)");
                    }
                }
              else
                victim->fd_nextsize = victim->bk_nextsize = victim;
            }

          mark_bin (av, victim_index);
          victim->bk = bck;
          victim->fd = fwd;
          fwd->bk = victim;
          bck->fd = victim;

#define MAX_ITERS       10000
          if (++iters >= MAX_ITERS)
            break;
        }

      /*
         If a large request, scan through the chunks of current bin in
         sorted order to find smallest that fits.  Use the skip list for this.
       */

      if (!in_smallbin_range (nb))
        {
          bin = bin_at (av, idx);

          /* skip scan if empty or largest chunk is too small */
          if ((victim = first (bin)) != bin
	      && (unsigned long) chunksize_nomask (victim)
	        >= (unsigned long) (nb))
            {
              victim = victim->bk_nextsize;
              while (((unsigned long) (size = chunksize (victim)) <
                      (unsigned long) (nb)))
                victim = victim->bk_nextsize;

              /* Avoid removing the first entry for a size so that the skip
                 list does not have to be rerouted.  */
              if (victim != last (bin)
		  && chunksize_nomask (victim)
		    == chunksize_nomask (victim->fd))
                victim = victim->fd;

              remainder_size = size - nb;
              unlink_chunk (av, victim);

              if (__glibc_unlikely (size >= TRIM_MIN_SIZE && trim_enabled ()))
                trim_note_alloc (av, victim, size, nb);

              /* Exhaust */
              if (remainder_size < MINSIZE)
                {
                  set_inuse_bit_at_offset (victim, size);
                  if (av != &main_arena)
		    set_non_main_arena (victim);
                }
              /* Split */
              else
                {
                  remainder = chunk_at_offset (victim, nb);
                  /* We cannot assume the unsorted list is empty and therefore
                     have to perform a complete insert here.  */
                  bck = unsorted_chunks (av);
                  fwd = bck->fd;
		  if (__glibc_unlikely (fwd->bk != bck))
		    malloc_printerr ("malloc(): corrupted unsorted chunks");
                  remainder->bk = bck;
                  remainder->fd = fwd;
                  bck->fd = remainder;
                  fwd->bk = remainder;
                  if (!in_smallbin_range (remainder_size))
                    {
                      remainder->fd_nextsize = NULL;
                      remainder->bk_nextsize = NULL;
                    }
                  set_head (victim, nb | PREV_INUSE |
                            (av != &main_arena ? NON_MAIN_ARENA : 0));
                  set_head (remainder, remainder_size | PREV_INUSE);
                  set_foot (remainder, remainder_size);
                }
              check_malloced_chunk (av, victim, nb);
              void *p = chunk2mem (victim);
              alloc_perturb (p, bytes);
              return p;
            }
        }

      /*
         Search for a chunk by scanning bins, starting with next largest
         bin. This search is strictly by best-fit; i.e., the smallest
         (with ties going to approximately the least recently used) chunk
         that fits is selected.

         The bitmap avoids needing to check that most blocks are nonempty.
         The particular case of skipping all bins during warm-up phases
         when no chunks have been returned yet is faster than it might look.
       */

      ++idx;
      bin = bin_at (av, idx);
      block = idx2block (idx);
      map = av->binmap[block];
      bit = idx2bit (idx);

      for (;; )
        {
          /* Skip rest of block if there are no more set bits in this block.  */
          if (bit > map || bit == 0)
            {
              do
                {
                  if (++block >= BINMAPSIZE) /* out of bins */
                    goto use_top;
                }
              while ((map = av->binmap[block]) == 0);

              bin = bin_at (av, (block << BINMAPSHIFT));
              bit = 1;
            }

          /* Advance to bin with set bit. There must be one. */
          while ((bit & map) == 0)
            {
              bin = next_bin (bin);
              bit <<= 1;
              assert (bit != 0);
            }

          /* Inspect the bin. It is likely to be non-empty */
          victim = last (bin);

          /*  If a false alarm (empty bin), clear the bit. */
          if (victim == bin)
            {
              av->binmap[block] = map &= ~bit; /* Write through */
              bin = next_bin (bin);
              bit <<= 1;
            }

          else
            {
              size = chunksize (victim);

              /*  We know the first chunk in this bin is big enough to use. */
              assert ((unsigned long) (size) >= (unsigned long) (nb));

              remainder_size = size - nb;

              /* unlink */
              unlink_chunk (av, victim);

              if (__glibc_unlikely (size >= TRIM_MIN_SIZE && trim_enabled ()))
                trim_note_alloc (av, victim, size, nb);

              /* Exhaust */
              if (remainder_size < MINSIZE)
                {
                  set_inuse_bit_at_offset (victim, size);
                  if (av != &main_arena)
		    set_non_main_arena (victim);
                }

              /* Split */
              else
                {
                  remainder = chunk_at_offset (victim, nb);

                  /* We cannot assume the unsorted list is empty and therefore
                     have to perform a complete insert here.  */
                  bck = unsorted_chunks (av);
                  fwd = bck->fd;
		  if (__glibc_unlikely (fwd->bk != bck))
		    malloc_printerr ("malloc(): corrupted unsorted chunks 2");
                  remainder->bk = bck;
                  remainder->fd = fwd;
                  bck->fd = remainder;
                  fwd->bk = remainder;

                  /* advertise as last remainder */
                  if (in_smallbin_range (nb))
                    av->last_remainder = remainder;
                  if (!in_smallbin_range (remainder_size))
                    {
                      remainder->fd_nextsize = NULL;
                      remainder->bk_nextsize = NULL;
                    }
                  set_head (victim, nb | PREV_INUSE |
                            (av != &main_arena ? NON_MAIN_ARENA : 0));
                  set_head (remainder, remainder_size | PREV_INUSE);
                  set_foot (remainder, remainder_size);
                }
              check_malloced_chunk (av, victim, nb);
              void *p = chunk2mem (victim);
              alloc_perturb (p, bytes);
              return p;
            }
        }

    use_top:
      /*
         If large enough, split off the chunk bordering the end of memory
         (held in av->top). Note that this is in accord with the best-fit
         search rule.  In effect, av->top is treated as larger (and thus
         less well fitting) than any other available chunk since it can
         be extended to be as large as necessary (up to system
         limitations).

         We require that av->top always exists (i.e., has size >=
         MINSIZE) after initialization, so if it would otherwise be
         exhausted by current request, it is replenished. (The main
         reason for ensuring it exists is that we may need MINSIZE space
         to put in fenceposts in sysmalloc.)
       */

      if ((av->line_root[0] != NULL && av->line_root[0]->max >= nb)
          || (av->line_root[1] != NULL && av->line_root[1]->max >= nb))
        {
          void *p = chunk2mem (line_malloc (av, nb));
          alloc_perturb (p, bytes);
          return p;
        }

      victim = av->top;
      size = chunksize (victim);

      if (__glibc_unlikely (size > av->system_mem))
        malloc_printerr ("malloc(): corrupted top size");

      if ((unsigned long) (size) >= (unsigned long) (nb + MINSIZE))
        {
          if (__glibc_unlikely (trim_enabled ())
              && av->trim_top_start < av->trim_top_end)
            trim_note_top_alloc (av, victim, nb);

          remainder_size = size - nb;
          remainder = chunk_at_offset (victim, nb);
          av->top = remainder;
          set_head (victim, nb | PREV_INUSE |
                    (av != &main_arena ? NON_MAIN_ARENA : 0));
          set_head (remainder, remainder_size | PREV_INUSE);

          check_malloced_chunk (av, victim, nb);
          void *p = chunk2mem (victim);
          alloc_perturb (p, bytes);
          return p;
        }

      /*
         Otherwise, relay to handle system-dependent cases
       */
      else
        {
          void *p = sysmalloc (nb, av);
          if (p != NULL)
            alloc_perturb (p, bytes);
          return p;
        }
    }
}

/*
   ------------------------------ free ------------------------------
 */

/* Free chunk P of SIZE bytes to the arena AV (which is not locked).
   Caller must ensure chunk and size are valid.  */
static __attribute_maybe_unused__ void
_int_free_chunk (mstate av, mchunkptr p, INTERNAL_SIZE_T size)
{
  /*
    Consolidate other non-mmapped chunks as they arrive.
  */

  if (!chunk_is_mmapped(p)) {

    if (SINGLE_THREAD_P)
      _int_free_merge_chunk (av, p, size);
    else
      {
	__libc_lock_lock (av->mutex);
	_int_free_merge_chunk (av, p, size);
	__libc_lock_unlock (av->mutex);
      }
  }
  /*
    If the chunk was allocated via mmap, release via munmap().
  */

  else {

    /* Preserve errno in case munmap sets it.  */
    int err = errno;

    /* See if the dynamic brk/mmap threshold needs adjusting.
       Dumped fake mmapped chunks do not affect the threshold.  */
    if (!mp_.no_dyn_threshold
        && chunksize_nomask (p) > mp_.mmap_threshold
        && chunksize_nomask (p) <= DEFAULT_MMAP_THRESHOLD_MAX)
      {
        mp_.mmap_threshold = chunksize (p);
        mp_.trim_threshold = 2 * mp_.mmap_threshold;
        LIBC_PROBE (memory_mallopt_free_dyn_thresholds, 2,
		    mp_.mmap_threshold, mp_.trim_threshold);
      }

    munmap_chunk (p);

    __set_errno (err);
  }
}

/* Record the use of AV for line_after_free when FREED bytes in chunks have
   just been freed.  */
static void
line_note_use (mstate av, INTERNAL_SIZE_T freed)
{
  INTERNAL_SIZE_T used = (av->system_mem - chunksize (av->top)
			  - av->line_free + freed);
  mchunkptr outside = line_outside (av);
  if (outside != NULL)
    {
      used -= chunksize (outside);
      line_use_cut (av, outside);
    }
  if (used > av->line_peak)
    av->line_peak = used;
}

/* Try to merge chunk P of SIZE bytes from locked arena AV with its neighbors.
   Put the resulting chunk on the appropriate bin list.  P must not be on a
   bin list yet, and it can be in use.  */
static void
_int_free_merge_chunk (mstate av, mchunkptr p, INTERNAL_SIZE_T size)
{
  mchunkptr nextchunk = chunk_at_offset(p, size);

  check_inuse_chunk (av, p);

  /* Lightweight tests: check whether the block is already the
     top block.  */
  if (__glibc_unlikely (p == av->top))
    malloc_printerr ("double free or corruption (top)");
  /* Or whether the next chunk is beyond the boundaries of the arena.  */
  if (__glibc_unlikely (contiguous (av)
			&& (char *) nextchunk
			>= ((char *) av->top + chunksize(av->top))))
    malloc_printerr ("double free or corruption (out)");
  /* Or whether the block is actually not marked used.  */
  if (__glibc_unlikely (!prev_inuse(nextchunk)))
    malloc_printerr ("double free or corruption (!prev)");

  INTERNAL_SIZE_T nextsize = chunksize(nextchunk);
  if (__glibc_unlikely (chunksize_nomask (nextchunk) <= CHUNK_HDR_SZ
                        || nextsize >= av->system_mem))
    malloc_printerr ("free(): invalid next size (normal)");

  free_perturb (chunk2mem(p), size - CHUNK_HDR_SZ);

  /* Consolidate backward.  */
  INTERNAL_SIZE_T freed = size;
  INTERNAL_SIZE_T old_size = 0;
  INTERNAL_SIZE_T merged_back = 0;
  if (!prev_inuse(p))
    {
      INTERNAL_SIZE_T prevsize = prev_size (p);
      merged_back = prevsize;
      size += prevsize;
      p = chunk_at_offset(p, -((long) prevsize));
      if (__glibc_unlikely (chunksize(p) != prevsize))
        malloc_printerr ("corrupted size vs. prev_size while consolidating");
      if (prevsize >= TRIM_MIN_SIZE && line_has (p) && line_enabled ()
          && nextchunk != av->top)
        old_size = prevsize;
      else
        {
          if (prevsize >= TRIM_MIN_SIZE && line_enabled ()
              && !line_has (p))
            line_use_cut (av, p);
          unlink_chunk (av, p);
        }
    }

  /* Write the chunk header, maybe after merging with the following chunk.  */
  INTERNAL_SIZE_T before = size;
  size = _int_free_create_chunk (av, p, size, nextchunk, nextsize, old_size);
  bool trim = size >= TRIM_MIN_SIZE && trim_enabled ();
  if (__glibc_unlikely (trim)
      && !trim_keeps_record (av, p, size, merged_back, before))
    trim_note_freed (av, p, size, merged_back, before);
  _int_free_maybe_trim (av, size);
  if (size >= TRIM_MIN_SIZE && line_enabled ())
    {
      line_note_use (av, freed);
      if (--av->line_skip <= 0)
	line_after_free (av);
    }
}

/* Create a chunk at P of SIZE bytes, with SIZE potentially increased
   to cover the immediately following chunk NEXTCHUNK of NEXTSIZE
   bytes (if NEXTCHUNK is unused).  The chunk at P is not actually
   read and does not have to be initialized.  After creation, it is
   placed on the appropriate bin list.  If OLD_SIZE is not 0, P is a chunk
   of that size in the tree and stays there.  The function returns the size
   of the new chunk.  */
static INTERNAL_SIZE_T
_int_free_create_chunk (mstate av, mchunkptr p, INTERNAL_SIZE_T size,
			mchunkptr nextchunk, INTERNAL_SIZE_T nextsize,
			INTERNAL_SIZE_T old_size)
{
  if (nextchunk != av->top)
    {
      /* get and clear inuse bit */
      bool nextinuse = inuse_bit_at_offset (nextchunk, nextsize);

      /* consolidate forward */
      uintptr_t released = UINTPTR_MAX;
      bool move = false;
      if (!nextinuse) {
	if (nextsize >= TRIM_MIN_SIZE && line_has (nextchunk))
	  {
	    released = ((struct line_node *) nextchunk)->released;
	    move = old_size == 0 && line_enabled ();
	  }
	else if (nextsize >= TRIM_MIN_SIZE && line_enabled ())
	  {
	    line_use_cut (av, nextchunk);
	    released = MAX (av->line_rest, (uintptr_t) nextchunk);
	  }
	if (!move)
	  unlink_chunk (av, nextchunk);
	else if (nextsize != prev_size (chunk_at_offset (nextchunk, nextsize)))
	  malloc_printerr ("corrupted size vs. prev_size");
	size += nextsize;
      } else
	clear_inuse_bit_at_offset(nextchunk, 0);

      mchunkptr bck, fwd;

      if (!in_smallbin_range (size))
        {
          /* Place large chunks in unsorted chunk list.  Large chunks are
             not placed into regular bins until after they have
             been given one chance to be used in malloc.

             This branch is first in the if-statement to help branch
             prediction on consecutive adjacent frees. */
          if (size >= TRIM_MIN_SIZE && line_enabled ())
            {
              set_head(p, size | PREV_INUSE);
              set_foot(p, size);
              if (old_size != 0)
                line_grow (av, (struct line_node *) p, size - old_size,
                           released);
              else if (move)
                line_move (av, (struct line_node *) nextchunk, p, size);
              else
                line_insert (av, p, released);
              check_free_chunk(av, p);
              return size;
            }
          bck = unsorted_chunks (av);
          fwd = bck->fd;
          if (__glibc_unlikely (fwd->bk != bck))
            malloc_printerr ("free(): corrupted unsorted chunks");
          p->fd_nextsize = NULL;
          p->bk_nextsize = NULL;
        }
      else
        {
          /* Place small chunks directly in their smallbin, so they
             don't pollute the unsorted bin. */
          int chunk_index = smallbin_index (size);
          bck = bin_at (av, chunk_index);
          fwd = bck->fd;

          if (__glibc_unlikely (fwd->bk != bck))
            malloc_printerr ("free(): chunks in smallbin corrupted");

          mark_bin (av, chunk_index);
        }

      p->bk = bck;
      p->fd = fwd;
      bck->fd = p;
      fwd->bk = p;

      set_head(p, size | PREV_INUSE);
      set_foot(p, size);

      check_free_chunk(av, p);
    }
  else
    {
      /* If the chunk borders the current high end of memory,
	 consolidate into top.  */
      size += nextsize;
      set_head(p, size | PREV_INUSE);
      av->top = p;
      check_chunk(av, p);
    }

  return size;
}

/* The parts of free for the release of idle free pages, called around
   _int_free_maybe_trim, which is left as it is.  They are not inlined,
   so that the paths of free stay as small as they were and cost no more
   when the release is disabled.

   trim_note_freed keeps the record of when the memory in P became free.
   P is the free chunk of SIZE bytes that free has just created, or the
   top chunk if it was merged into it.  It contains the free chunk of
   MERGED_BACK bytes before the memory just freed, or none if
   MERGED_BACK is 0, and is followed by a free chunk that it was merged
   with if SIZE is larger than BEFORE.  This must run before the top
   chunk is trimmed, which can unmap P.  */
static void __attribute_noinline__
trim_note_freed (mstate av, mchunkptr p, INTERNAL_SIZE_T size,
		 INTERNAL_SIZE_T merged_back, INTERNAL_SIZE_T before)
{
  if (p == av->top)
    trim_note_top (av, p, merged_back);
  else
    trim_note_free (av, p, size, merged_back, chunk_at_offset (p, before),
		    size - before);
}

/* trim_after_free runs after _int_free_maybe_trim has trimmed the top
   chunk, when trim_check_release sees that the range of released pages
   of the top chunk may have to be clamped, or that trim_release_idle
   has a time to work with or may read the clock.  This is the only
   place where free memory below the top is released, see
   TRIM_MIN_SIZE.  errno is left unchanged.  */
static void __attribute_noinline__
trim_after_free (mstate av)
{
  int err = errno;

  trim_clamp_top (av);
  if (av->trim_free_time != 0 || av->trim_skip <= 0)
    trim_release_idle (av);
  __set_errno (err);
}

/* Return true if line_after_free can trim the top chunk of AV and it is worth
   it: it is as large as the chunks in the trees, or it is all of a heap that
   might go away.  */
static bool
line_can_trim_top (mstate av)
{
  return (line_top_enabled ()
	  && (chunksize (av->top) >= TRIM_MIN_SIZE
	      || (av != &main_arena
		  && av->top == chunk_at_offset (heap_for_ptr (av->top),
						 sizeof (heap_info)))));
}

/* Trim the top chunk of AV if there is more than KEEP bytes with the
   RESIDENT ones outside of it.  Like other free memory, it is released in
   steps of about a huge page and only if all of the step is beyond KEEP.
   Memory before FLOOR stays.  Return true if memory was released.  */
static bool
line_trim_top (mstate av, INTERNAL_SIZE_T resident, INTERNAL_SIZE_T keep,
	       uintptr_t floor)
{
  INTERNAL_SIZE_T size = chunksize (av->top);
  struct line_time begin;
  int trimmed = 0;

  if (resident + size <= keep || !line_can_trim_top (av))
    return false;

  /* systrim and heap_trim can release this much.  Stop at the start of a huge
     page if it is more than one.  With thp_pagesize they only release whole
     huge pages.  */
  size_t bytes = 0, rest = 0;
  if (size > mp_.top_pad + MINSIZE + 1)
    bytes = size - mp_.top_pad - MINSIZE - 1;
  size_t step = mp_.thp_pagesize;
  if (step == 0)
    step = (((uintptr_t) av->top + size - 1) & (LINE_STEP - 1)) + 1;
  if (bytes > step)
    {
      rest = bytes - step;
      bytes = step;
    }
  /* Do not ask the system for the time if they would do nothing.  But
     heap_trim can release a whole heap.  */
  if (av == &main_arena
      ? bytes < MAX (mp_.thp_pagesize, GLRO (dl_pagesize))
      : (bytes < heap_for_ptr (av->top)->pagesize
	 && av->top != chunk_at_offset (heap_for_ptr (av->top),
					sizeof (heap_info))))
    return false;
  if (bytes > resident + size - keep
      || (uintptr_t) av->top + size - bytes < floor
      || !line_begin (av, &begin))
    return false;

  if (av != &main_arena)
    trimmed = heap_trim (heap_for_ptr (av->top), mp_.top_pad + rest, true);
#ifndef MORECORE_CANNOT_TRIM
  else
    trimmed = systrim (mp_.top_pad + rest, av);
#endif
  if (trimmed != 0)
    line_pay (av, &begin);
  return trimmed != 0;
}

/* If the total unused topmost memory exceeds trim threshold, ask malloc_trim
   to reduce top.  */
static void
trim_top (mstate av)
{
  /* Preserve errno.  */
  int err = errno;

  if (av == &main_arena)
    {
#ifndef MORECORE_CANNOT_TRIM
      if (chunksize (av->top) >= mp_.trim_threshold)
	systrim (mp_.top_pad, av);
#endif
    }
  else
    {
      /* Always try heap_trim, even if the top chunk is not large,
	 because the corresponding heap might go away.  */
      heap_info *heap = heap_for_ptr (top (av));

      assert (heap->ar_ptr == av);
      heap_trim (heap, mp_.top_pad, false);
    }

  __set_errno (err);
}

static void
_int_free_maybe_trim (mstate av, INTERNAL_SIZE_T size)
{
  /* We don't want to trim on each free.  As a compromise, trimming is attempted
     if ATTEMPT_TRIMMING_THRESHOLD is reached.  Without a threshold set by the
     user, line_after_free does it instead, as long as the arena has a thread:
     this could be the last free in it.  */
  if (size >= ATTEMPT_TRIMMING_THRESHOLD
      && !av->no_mmap
      && (!line_top_enabled ()
	  || atomic_load_relaxed (&av->attached_threads) == 0))
    trim_top (av);
}

/*
  ------------------------------ realloc ------------------------------
*/

static void *
_int_realloc (mstate av, mchunkptr oldp, INTERNAL_SIZE_T oldsize,
	     INTERNAL_SIZE_T nb)
{
  mchunkptr        newp;            /* chunk to return */
  INTERNAL_SIZE_T  newsize;         /* its size */
  void*          newmem;          /* corresponding user mem */

  mchunkptr        next;            /* next contiguous chunk after oldp */

  mchunkptr        remainder;       /* extra space at end of newp */
  unsigned long    remainder_size;  /* its size */

  /* Record of the part of the next chunk that stays free when the chunk
     grows into it, for the release of idle free pages.  */
  bool trim_kept = false;
  uint64_t trim_freed = 0;
  uintptr_t trim_suffix = UINTPTR_MAX;

  /* oldmem size */
  if (__glibc_unlikely (chunksize_nomask (oldp) <= CHUNK_HDR_SZ
                        || oldsize >= av->system_mem
                        || oldsize != chunksize (oldp)))
    malloc_printerr ("realloc(): invalid old size");

  check_inuse_chunk (av, oldp);

  /* All callers already filter out mmap'ed chunks.  */
  assert (!chunk_is_mmapped (oldp));

  next = chunk_at_offset (oldp, oldsize);
  INTERNAL_SIZE_T nextsize = chunksize (next);
  if (__glibc_unlikely (chunksize_nomask (next) <= CHUNK_HDR_SZ
                        || nextsize >= av->system_mem))
    malloc_printerr ("realloc(): invalid next size");

  if ((unsigned long) (oldsize) >= (unsigned long) (nb))
    {
      /* already big enough; split below */
      newp = oldp;
      newsize = oldsize;
    }

  else
    {
      /* Try to expand forward into top */
      if (next == av->top &&
          (unsigned long) (newsize = oldsize + nextsize) >=
          (unsigned long) (nb + MINSIZE))
        {
          if (__glibc_unlikely (trim_enabled ())
              && av->trim_top_start < av->trim_top_end)
            trim_note_top_alloc (av, next, nb - oldsize);

          set_head_size (oldp, nb | (av != &main_arena ? NON_MAIN_ARENA : 0));
          av->top = chunk_at_offset (oldp, nb);
          set_head (av->top, (newsize - nb) | PREV_INUSE);
          check_inuse_chunk (av, oldp);
          return chunk2mem (oldp);
        }

      /* Try to expand forward into next chunk;  split off remainder below */
      else if (next != av->top &&
               !inuse (next) &&
               (unsigned long) (newsize = oldsize + nextsize) >=
               (unsigned long) (nb))
        {
          newp = oldp;
          if (nextsize >= TRIM_MIN_SIZE && line_enabled ())
            {
              line_use (av, (uintptr_t) oldp + nb);
              remainder = chunk_at_offset (oldp, nb);
              remainder_size = newsize - nb;
              if (remainder_size >= TRIM_MIN_SIZE)
                {
                  if (nextsize != prev_size (chunk_at_offset (next, nextsize)))
                    malloc_printerr ("corrupted size vs. prev_size");
                  if (line_has (next))
                    line_move (av, (struct line_node *) next, remainder,
                               remainder_size);
                  else
                    {
                      unlink_chunk (av, next);
                      set_head (remainder, remainder_size | PREV_INUSE);
                      set_foot (remainder, remainder_size);
                      line_insert (av, remainder,
                                   MAX (av->line_rest, (uintptr_t) remainder));
                    }
                  set_head_size (oldp, nb | (av != &main_arena
                                             ? NON_MAIN_ARENA : 0));
                  check_inuse_chunk (av, oldp);
                  return chunk2mem (oldp);
                }
            }
          unlink_chunk (av, next);
          /* After unlink_chunk, which reads the bin links that
             trim_note_alloc can write to.  */
          if (__glibc_unlikely (trim_enabled ()))
            {
              trim_note_alloc (av, next, nextsize, nb - oldsize);
              if (nextsize - (nb - oldsize) >= TRIM_MIN_SIZE)
                {
                  mchunkptr rest = chunk_at_offset (next, nb - oldsize);
                  bool released;
                  trim_kept = trim_record_get (rest, &trim_freed, &released);
                  if (trim_kept && released)
                    trim_suffix = 0;
                  else if (trim_kept
                           && (trim_record_at (rest)->time & TRIM_PARTIAL))
                    {
                      size_t ps = GLRO (dl_pagesize);
                      uintptr_t lo = ALIGN_UP ((uintptr_t) rest + TRIM_KEEP, ps);
                      uintptr_t hi = ALIGN_DOWN ((uintptr_t) next + nextsize,
                                                 ps);
                      trim_suffix = trim_prefix_end (rest, lo, hi, ps);
                    }
                }
            }
        }

      /* allocate, copy, free */
      else
        {
          newmem = _int_malloc (av, nb - MALLOC_ALIGN_MASK);
          if (newmem == NULL)
            return NULL; /* propagate failure */

          newp = mem2chunk (newmem);
          newsize = chunksize (newp);

          /*
             Avoid copy if newp is next chunk after oldp.
           */
          if (newp == next)
            {
              newsize += oldsize;
              newp = oldp;
              /* What is left was never in use.  */
              if (line_enabled () && chunk_at_offset (oldp, newsize) == av->top)
                {
                  remainder_size = newsize - nb + chunksize (av->top);
                  av->top = chunk_at_offset (oldp, nb);
                  set_head (av->top, remainder_size | PREV_INUSE);
                  set_head_size (oldp, nb | (av != &main_arena
                                             ? NON_MAIN_ARENA : 0));
                  check_inuse_chunk (av, oldp);
                  _int_free_maybe_trim (av, remainder_size);
                  return chunk2mem (oldp);
                }
            }
          else
            {
	      void *oldmem = chunk2mem (oldp);
	      memcpy (newmem, oldmem, memsize (oldp));
	      _int_free_merge_chunk (av, oldp, chunksize (oldp));
	      check_inuse_chunk (av, newp);
	      return newmem;
            }
        }
    }

  /* If possible, free extra space in old or extended chunk */

  assert ((unsigned long) (newsize) >= (unsigned long) (nb));

  remainder_size = newsize - nb;

  if (remainder_size < MINSIZE)   /* not enough extra to split off */
    {
      set_head_size (newp, newsize | (av != &main_arena ? NON_MAIN_ARENA : 0));
      set_inuse_bit_at_offset (newp, newsize);
    }
  else   /* split remainder */
    {
      remainder = chunk_at_offset (newp, nb);
      set_head_size (newp, nb | (av != &main_arena ? NON_MAIN_ARENA : 0));
      set_head (remainder, remainder_size | PREV_INUSE |
                (av != &main_arena ? NON_MAIN_ARENA : 0));
      /* Mark remainder as inuse so free() won't complain */
      set_inuse_bit_at_offset (remainder, remainder_size);
      av->trim_probed = NULL;
      _int_free_merge_chunk (av, remainder, chunksize (remainder));

      /* Free gave the remainder a new record.  If it is still the part of
         the next chunk that stayed free, it had been free for longer, so
         give it back its old record.  */
      if (trim_kept && remainder != av->top
          && chunksize (remainder) == remainder_size)
        trim_restore_suffix (av, remainder, remainder_size, trim_freed,
                             trim_suffix);
    }

  check_inuse_chunk (av, newp);
  return chunk2mem (newp);
}

/*
   ------------------------------ memalign ------------------------------
 */

/* BYTES is user requested bytes, not requested chunksize bytes.
   ALIGNMENT is a power of 2 larger than or equal to MINSIZE.  */
static void *
_int_memalign (mstate av, size_t alignment, size_t bytes)
{
  mchunkptr p, newp;

  if (bytes > PTRDIFF_MAX || alignment > PTRDIFF_MAX)
    {
      __set_errno (ENOMEM);
      return NULL;
    }
  size_t nb = checked_request2size (bytes);

  /* Call malloc with worst case padding to hit alignment.  ALIGNMENT is a
     power of 2, so it tops out at (PTRDIFF_MAX >> 1) + 1, leaving plenty of
     space to add MINSIZE and whatever checked_request2size adds to BYTES to
     get NB.  Consequently, total below also does not overflow.  */
  if (av != NULL)
    {
      av->trim_no_count = true;
      av->trim_held_to = 0;
    }
  void *m = _int_malloc (av, nb + alignment + MINSIZE);
  if (av != NULL)
    av->trim_no_count = false;

  if (m == NULL)
    return NULL;

  p = mem2chunk (m);

  if (chunk_is_mmapped (p))
    {
      newp = mem2chunk (PTR_ALIGN_UP (m, alignment));
      p = mmap_set_chunk (mmap_base (p), mmap_size (p),
			  (uintptr_t)newp - mmap_base (p), mmap_is_hp (p));
      return chunk2mem (p);
    }

  size_t size = chunksize (p);

  /* If not already aligned, align the chunk.  Add MINSIZE before aligning
     so we can always free the alignment padding.  */
  if (!PTR_IS_ALIGNED (m, alignment))
    {
      newp = mem2chunk (ALIGN_UP ((uintptr_t)m + MINSIZE, alignment));
      size_t leadsize = PTR_DIFF (newp, p);
      size -= leadsize;

      /* Create a new chunk from the alignment padding and free it.  */
      int arena_flag = av != &main_arena ? NON_MAIN_ARENA : 0;
      set_head (newp, size | PREV_INUSE | arena_flag);
      set_inuse_bit_at_offset (newp, size);
      set_head_size (p, leadsize | arena_flag);
      _int_free_merge_chunk (av, p, leadsize);
      p = newp;
    }

  /* Free a chunk at the end if large enough.  */
  if (size - nb >= MINSIZE)
    {
      mchunkptr nextchunk = chunk_at_offset (p, size);
      mchunkptr remainder = chunk_at_offset (p, nb);
      set_head_size (p, nb);
      INTERNAL_SIZE_T rest = size - nb;
      size = _int_free_create_chunk (av, remainder, rest, nextchunk,
				     chunksize (nextchunk), 0);
      bool trim = size >= TRIM_MIN_SIZE && trim_enabled ();
      if (__glibc_unlikely (trim))
	trim_note_freed (av, remainder, size, 0, rest);
      _int_free_maybe_trim (av, size);
      if (__glibc_unlikely (trim))
	trim_check_release (av);
    }

  if (__glibc_unlikely (trim_enabled ()) && av->trim_held_to != 0)
    trim_note_held (av, p, nb);

  check_inuse_chunk (av, p);
  return chunk2mem (p);
}


/*
   ------------------------------ malloc_trim ------------------------------
 */

/* Return the whole pages of PAGESIZE bytes inside free chunk P of SIZE
   bytes in AV to the system.  The first SKIP bytes of the chunk are kept,
   because they hold the chunk header and the bin links.  Return 1 if
   the pages were returned and 0 if the chunk has none.  Return -1 if
   madvise failed, which it can do after returning some of the pages,
   for instance when it reaches a locked page.  */
static int
release_free_pages (mstate av, mchunkptr p, INTERNAL_SIZE_T size, size_t skip,
		    size_t pagesize)
{
  const size_t psm1 = pagesize - 1;

  if (size <= psm1 + skip)
    return 0;

  /* See whether the chunk contains at least one unused page.  */
  char *paligned_mem = (char *) (((uintptr_t) p + skip + psm1) & ~psm1);

  assert ((char *) chunk2mem (p) + 2 * CHUNK_HDR_SZ <= paligned_mem);
  assert ((char *) p + size > paligned_mem);

  /* This is the size we could potentially free.  */
  size -= paligned_mem - (char *) p;

  if (size <= psm1)
    return 0;

#if MALLOC_DEBUG
  /* When debugging we simulate destroying the memory content.  */
  memset (paligned_mem, 0x89, size & ~psm1);
#endif
  if (heap_release (av, (uintptr_t) paligned_mem,
		    (uintptr_t) paligned_mem + (size & ~psm1)) != 0)
    return -1;
  return 1;
}

static int
mtrim (mstate av, size_t pad)
{
  const size_t ps = GLRO (dl_pagesize);
  int psindex = bin_index (ps);

  int result = 0;
  for (int i = 1; i < NBINS; ++i)
    if (i == 1 || i >= psindex)
      {
        mbinptr bin = bin_at (av, i);

        /* A failed madvise counts as well, since it may have returned
           some of the pages.  With the release of idle free pages, the
           record of each chunk of TRIM_MIN_SIZE bytes or more is kept,
           and marks the chunk as released when madvise succeeded.  */
        for (mchunkptr p = last (bin); p != bin; p = p->bk)
          {
            INTERNAL_SIZE_T size = chunksize (p);
            size_t skip = sizeof (struct malloc_chunk);
            if (trim_enabled () && size >= TRIM_MIN_SIZE)
              skip = TRIM_KEEP;
            int released = release_free_pages (av, p, size, skip, ps);
            if (released != 0)
              result = 1;
            if ((released > 0 || (MALLOC_DEBUG && released < 0))
                && __glibc_unlikely (trim_enabled ()))
              trim_note_trimmed (p, released > 0);
            if (released > 0 && line_enabled () && p == line_outside (av))
              av->line_rest = MIN (av->line_rest,
                                   line_first_page ((struct line_node *) p));
          }
      }

  /* Also those that count as released: madvise can have failed, and the
     kernel can have brought pages back for a huge page.  */
  for (struct line_node *n = line_successor (av, NULL); n != NULL;
       n = line_successor (av, n))
    {
      uintptr_t lo = line_first_page (n);
      uintptr_t hi = ALIGN_DOWN ((uintptr_t) n + chunksize (&n->chunk), ps);
      if (lo >= hi)
	continue;
      if (chunksize (&n->chunk) != prev_size (next_chunk (&n->chunk)))
	malloc_printerr ("corrupted size vs. prev_size");
      result = 1;
      if (heap_release (av, lo, hi) == 0
	  && n->released > lo)
	{
	  av->line_released += n->released - lo;
	  n->released = lo;
	  line_pull_up (n);
	}
    }

  /* free leaves the top chunk of the other arenas to line_after_free.  */
  if (av != &main_arena && line_top_enabled ())
    while (heap_trim (heap_for_ptr (av->top), pad, true))
      result = 1;
  /* Also the rest of the huge page in which the heap ends.  */
  if (av != &main_arena)
    shrink_heap (heap_for_ptr (av->top), 0);

#ifndef MORECORE_CANNOT_TRIM
  if (av == &main_arena)
    result |= systrim (pad, av);
  if (__glibc_unlikely (trim_enabled ()))
    trim_clamp_top (av);
  return result;

#else
  return result;
#endif
}


int
__malloc_trim (size_t s)
{
  int result = 0;

  mstate ar_ptr = &main_arena;
  do
    {
      __libc_lock_lock (ar_ptr->mutex);
      result |= mtrim (ar_ptr, s);
      __libc_lock_unlock (ar_ptr->mutex);

      ar_ptr = ar_ptr->next;
    }
  while (ar_ptr != &main_arena);

  return result;
}


/*
   ------------------------- malloc_usable_size -------------------------
 */

static size_t
musable (void *mem)
{
  mchunkptr p = mem2chunk (mem);

  if (chunk_is_mmapped (p))
    return memsize (p);
  else if (inuse (p))
    return memsize (p);

  return 0;
}

#if IS_IN (libc)
size_t
__malloc_usable_size (void *m)
{
  if (m == NULL)
    return 0;
  return musable (m);
}
#endif /* IS_IN (libc) */

/* Blocks of up to SMALL_MAX bytes, in small.c, which gets memory for them from
   the arenas.  Return how much of it is free.  */
static size_t small_unused (size_t *blocks);

/*
   ------------------------------ mallinfo ------------------------------
   Accumulate malloc statistics for arena AV into M.
 */
static void
int_mallinfo (mstate av, struct mallinfo2 *m)
{
  size_t i;
  mbinptr b;
  mchunkptr p;
  INTERNAL_SIZE_T avail;
  int nblocks;

  check_malloc_state (av);

  /* Account for top */
  avail = chunksize (av->top);
  nblocks = 1;  /* top always exists */
  avail += av->line_free;
  nblocks += av->line_count;

  /* traverse regular bins */
  for (i = 1; i < NBINS; ++i)
    {
      b = bin_at (av, i);
      for (p = last (b); p != b; p = p->bk)
        {
          ++nblocks;
          avail += chunksize (p);
        }
    }

  m->ordblks += nblocks;
  m->fordblks += avail;
  m->uordblks += av->system_mem - avail;
  m->arena += av->system_mem;
  if (av == &main_arena)
    {
      m->hblks = mp_.n_mmaps;
      m->hblkhd = mp_.mmapped_mem;
      m->usmblks = 0;
      m->keepcost = chunksize (av->top);
    }
}


struct mallinfo2
__libc_mallinfo2 (void)
{
  struct mallinfo2 m;
  mstate ar_ptr;

  memset (&m, 0, sizeof (m));
  size_t blocks, unused = small_unused (&blocks);
  ar_ptr = &main_arena;
  do
    {
      __libc_lock_lock (ar_ptr->mutex);
      int_mallinfo (ar_ptr, &m);
      __libc_lock_unlock (ar_ptr->mutex);

      ar_ptr = ar_ptr->next;
    }
  while (ar_ptr != &main_arena);

  unused = MIN (unused, m.uordblks);
  m.ordblks += blocks;
  m.uordblks -= unused;
  m.fordblks += unused;
  return m;
}
libc_hidden_def (__libc_mallinfo2)

struct mallinfo
__libc_mallinfo (void)
{
  struct mallinfo m;
  struct mallinfo2 m2 = __libc_mallinfo2 ();

  m.arena = m2.arena;
  m.ordblks = m2.ordblks;
  m.smblks = 0;
  m.hblks = m2.hblks;
  m.hblkhd = m2.hblkhd;
  m.usmblks = m2.usmblks;
  m.fsmblks = 0;
  m.uordblks = m2.uordblks;
  m.fordblks = m2.fordblks;
  m.keepcost = m2.keepcost;

  return m;
}


/*
   ------------------------------ malloc_stats ------------------------------
 */

void
__malloc_stats (void)
{
  int i;
  mstate ar_ptr;
  size_t in_use_b = mp_.mmapped_mem, system_b = in_use_b;
  size_t blocks, unused = small_unused (&blocks);

  _IO_flockfile (stderr);
  int old_flags2 = stderr->_flags2;
  stderr->_flags2 |= _IO_FLAGS2_NOTCANCEL;
  for (i = 0, ar_ptr = &main_arena;; i++)
    {
      struct mallinfo2 mi;

      memset (&mi, 0, sizeof (mi));
      __libc_lock_lock (ar_ptr->mutex);
      int_mallinfo (ar_ptr, &mi);
      fprintf (stderr, "Arena %d:\n", i);
      fprintf (stderr, "system bytes     = %10u\n", (unsigned int) mi.arena);
      fprintf (stderr, "in use bytes     = %10u\n", (unsigned int) mi.uordblks);
#if MALLOC_DEBUG > 1
      if (i > 0)
        dump_heap (heap_for_ptr (top (ar_ptr)));
#endif
      system_b += mi.arena;
      in_use_b += mi.uordblks;
      __libc_lock_unlock (ar_ptr->mutex);
      ar_ptr = ar_ptr->next;
      if (ar_ptr == &main_arena)
        break;
    }
  unused = MIN (unused, in_use_b);
  in_use_b -= unused;
  /* The arenas count each slab of small.c as used.  */
  fprintf (stderr, "Slabs of small blocks:\n");
  fprintf (stderr, "free bytes       = %10u\n", (unsigned int) unused);
  fprintf (stderr, "Total (incl. mmap):\n");
  fprintf (stderr, "system bytes     = %10u\n", (unsigned int) system_b);
  fprintf (stderr, "in use bytes     = %10u\n", (unsigned int) in_use_b);
  fprintf (stderr, "max mmap regions = %10u\n", (unsigned int) mp_.max_n_mmaps);
  fprintf (stderr, "max mmap bytes   = %10lu\n",
           (unsigned long) mp_.max_mmapped_mem);
  stderr->_flags2 = old_flags2;
  _IO_funlockfile (stderr);
}


/*
   ------------------------------ mallopt ------------------------------
 */
static __always_inline int
do_set_trim_threshold (size_t value)
{
  LIBC_PROBE (memory_mallopt_trim_threshold, 3, value, mp_.trim_threshold,
	      mp_.no_dyn_threshold);
  mp_.trim_threshold = value;
  mp_.trim_threshold_set = true;
  mp_.no_dyn_threshold = 1;
  return 1;
}

static __always_inline int
do_set_top_pad (size_t value)
{
  LIBC_PROBE (memory_mallopt_top_pad, 3, value, mp_.top_pad,
	      mp_.no_dyn_threshold);
  mp_.top_pad = value;
  mp_.no_dyn_threshold = 1;
  return 1;
}

static __always_inline int
do_set_mmap_threshold (size_t value)
{
  LIBC_PROBE (memory_mallopt_mmap_threshold, 3, value, mp_.mmap_threshold,
	      mp_.no_dyn_threshold);
  mp_.mmap_threshold = value;
  mp_.no_dyn_threshold = 1;
  return 1;
}

static __always_inline int
do_set_mmaps_max (int32_t value)
{
  LIBC_PROBE (memory_mallopt_mmap_max, 3, value, mp_.n_mmaps_max,
	      mp_.no_dyn_threshold);
  mp_.n_mmaps_max = value;
  mp_.no_dyn_threshold = 1;
  return 1;
}

static __always_inline int
do_set_mallopt_check (int32_t value)
{
  return 1;
}

static __always_inline int
do_set_perturb_byte (int32_t value)
{
  LIBC_PROBE (memory_mallopt_perturb, 2, value, perturb_byte);
  perturb_byte = value;
  return 1;
}

static __always_inline int
do_set_arena_test (size_t value)
{
  LIBC_PROBE (memory_mallopt_arena_test, 2, value, mp_.arena_test);
  mp_.arena_test = value;
  return 1;
}

static __always_inline int
do_set_arena_max (size_t value)
{
  LIBC_PROBE (memory_mallopt_arena_max, 2, value, mp_.arena_max);
  mp_.arena_max = value;
  return 1;
}

#if USE_TCACHE
static __always_inline int
do_set_tcache_max (size_t value)
{
  if (value > PTRDIFF_MAX)
    return 0;

  size_t nb = checked_request2size (value);
  size_t tc_idx = csize2tidx (nb);

  if (tc_idx >= TCACHE_SMALL_BINS)
    tc_idx = large_csize2tidx (nb);

  LIBC_PROBE (memory_tunable_tcache_max_bytes, 2, value, mp_.tcache_max_bytes);

  if (tc_idx < TCACHE_MAX_BINS)
    {
      if (tc_idx < TCACHE_SMALL_BINS)
	mp_.tcache_small_bins = tc_idx + 1;
      mp_.tcache_max_bytes = nb + 1;
      return 1;
    }

  return 0;
}

static __always_inline int
do_set_tcache_count (size_t value)
{
  if (value <= MAX_TCACHE_COUNT)
    {
      LIBC_PROBE (memory_tunable_tcache_count, 2, value, mp_.tcache_count);
      mp_.tcache_count = value;
      return 1;
    }
  return 0;
}

#endif

static __always_inline int
do_set_mxfast (size_t value)
{
  return 1;
}

static __always_inline int
do_set_trim_overhead (int32_t value)
{
  LIBC_PROBE (memory_tunable_trim_overhead, 2, value, mp_.trim_overhead);
  mp_.trim_overhead = value;
  return 1;
}

#ifdef HAVE_THP
static __always_inline enum thp_mode_t
get_dl_thp_mode (void)
{
  return GL(dl_thp_mode);
}

static __always_inline unsigned long int
get_dl_elf_thp_pagesize (void)
{
  return GL(dl_elf_thp_pagesize);
}
#else
static __always_inline enum thp_mode_t
get_dl_thp_mode (void)
{
  enum thp_mode_t mode = atomic_load_relaxed (&mmap_thp_mode);
  return mode == thp_mode_unknown ? __get_thp_mode () : mode;
}
# define get_dl_elf_thp_pagesize()	__get_thp_size ()
#endif

static __always_inline int
do_set_hugetlb (size_t value)
{
  /* If __get_thp_mode and __get_thp_size have been called during
     startup, don't call them again here.  */
  enum thp_mode_t thp_mode = get_dl_thp_mode ();

  /* Enable THP if MALLOC_DEFAULT_THP_PAGESIZE is non-zero.  */
  if (MALLOC_DEFAULT_THP_PAGESIZE > 0)
    {
      /* If thp_mode is unknown, THP segment load is disabled by
	 GLIBC_TUNABLES=glibc.elf.thp=0.  In this case, set
	 mp_.thp_mode to madvise.  Otherwise, set it to thp_mode to
	 keep mp_.thp_mode in sync with GL(dl_thp_mode).  */
      if (thp_mode == thp_mode_unknown)
	mp_.thp_mode = thp_mode_madvise;
      else
	mp_.thp_mode = thp_mode;
      mp_.thp_pagesize = MALLOC_DEFAULT_THP_PAGESIZE;
    }

  if (value == 0)
    {
      /* Turn off THP support completely.  */
      mp_.thp_mode = thp_mode_never;
      mp_.thp_pagesize = 0;
    }
  else if (value == 1)
    {
      /* Avoid querying the THP page size/mode since accessing /sys/kernel/mm
	 is relatively slow and might not be accessible in containers.  */
      if (MALLOC_DEFAULT_THP_PAGESIZE > 0)
	return 0;

      if (thp_mode == thp_mode_unknown)
	{
	  /* Call __get_thp_mode and __get_thp_size when THP segment load
	     is disabled.  */
	  mp_.thp_mode = __get_thp_mode ();
	  if (mp_.thp_mode == thp_mode_madvise
	      || mp_.thp_mode == thp_mode_always)
	    mp_.thp_pagesize = __get_thp_size ();
	}
      else
	{
	  /* THP segment load is enabled.  GL(dl_elf_thp_pagesize) is
	     set to DL_MAP_DEFAULT_THP_PAGESIZE if it isn't zero.  In
	     this case, call get_capped_thp_size () instead of using
	     DL_MAP_DEFAULT_THP_PAGESIZE for malloc.  */
	  mp_.thp_mode = thp_mode;
	  if (DL_MAP_DEFAULT_THP_PAGESIZE != 0)
	    mp_.thp_pagesize = get_capped_thp_size ();
	  else
	    mp_.thp_pagesize = get_dl_elf_thp_pagesize ();
	}
    }
  else if (value >= 2)
    __get_hugepage_config (value == 2 ? 0 : value, &mp_.hp_pagesize,
			      &mp_.hp_flags);
  return 0;
}

int
__libc_mallopt (int param_number, int value)
{
  mstate av = &main_arena;
  int res = 1;

  __libc_lock_lock (av->mutex);

  LIBC_PROBE (memory_mallopt, 2, param_number, value);

  /* Many of these helper functions take a size_t.  We do not worry
     about overflow here, because negative int values will wrap to
     very large size_t values and the helpers have sufficient range
     checking for such conversions.  Many of these helpers are also
     used by the tunables macros in arena.c.  */

  switch (param_number)
    {
    case M_MXFAST:
      res = do_set_mxfast (value);
      break;

    case M_TRIM_THRESHOLD:
      res = do_set_trim_threshold (value);
      break;

    case M_TOP_PAD:
      res = do_set_top_pad (value);
      break;

    case M_MMAP_THRESHOLD:
      res = do_set_mmap_threshold (value);
      break;

    case M_MMAP_MAX:
      res = do_set_mmaps_max (value);
      break;

    case M_CHECK_ACTION:
      res = do_set_mallopt_check (value);
      break;

    case M_PERTURB:
      res = do_set_perturb_byte (value);
      break;

    case M_ARENA_TEST:
      if (value > 0)
	res = do_set_arena_test (value);
      break;

    case M_ARENA_MAX:
      if (value > 0)
	res = do_set_arena_max (value);
      break;
    }
  __libc_lock_unlock (av->mutex);
  return res;
}
libc_hidden_def (__libc_mallopt)


/*
   -------------------- Alternative MORECORE functions --------------------
 */


/*
   General Requirements for MORECORE.

   The MORECORE function must have the following properties:

   If MORECORE_CONTIGUOUS is false:

 * MORECORE must allocate in multiples of pagesize. It will
      only be called with arguments that are multiples of pagesize.

 * MORECORE(0) must return an address that is at least
      MALLOC_ALIGNMENT aligned. (Page-aligning always suffices.)

   else (i.e. If MORECORE_CONTIGUOUS is true):

 * Consecutive calls to MORECORE with positive arguments
      return increasing addresses, indicating that space has been
      contiguously extended.

 * MORECORE need not allocate in multiples of pagesize.
      Calls to MORECORE need not have args of multiples of pagesize.

 * MORECORE need not page-align.

   In either case:

 * MORECORE may allocate more memory than requested. (Or even less,
      but this will generally result in a malloc failure.)

 * MORECORE must not allocate memory when given argument zero, but
      instead return one past the end address of memory from previous
      nonzero call. This malloc does NOT call MORECORE(0)
      until at least one call with positive arguments is made, so
      the initial value returned is not important.

 * Even though consecutive calls to MORECORE need not return contiguous
      addresses, it must be OK for malloc'ed chunks to span multiple
      regions in those cases where they do happen to be contiguous.

 * MORECORE need not handle negative arguments -- it may instead
      just return MORECORE_FAILURE when given negative arguments.
      Negative arguments are always multiples of pagesize. MORECORE
      must not misinterpret negative args as large positive unsigned
      args. You can suppress all such calls from even occurring by defining
      MORECORE_CANNOT_TRIM,

   There is some variation across systems about the type of the
   argument to sbrk/MORECORE. If size_t is unsigned, then it cannot
   actually be size_t, because sbrk supports negative args, so it is
   normally the signed type of the same width as size_t (sometimes
   declared as "intptr_t", and sometimes "ptrdiff_t").  It doesn't much
   matter though. Internally, we use "long" as arguments, which should
   work across all reasonable possibilities.

   Additionally, if MORECORE ever returns failure for a positive
   request, then mmap is used as a noncontiguous system allocator. This
   is a useful backup strategy for systems with holes in address spaces
   -- in this case sbrk cannot contiguously expand the heap, but mmap
   may be able to map noncontiguous space.

   If you'd like mmap to ALWAYS be used, you can define MORECORE to be
   a function that always returns MORECORE_FAILURE.

   If you are using this malloc with something other than sbrk (or its
   emulation) to supply memory regions, you probably want to set
   MORECORE_CONTIGUOUS as false.  As an example, here is a custom
   allocator kindly contributed for pre-OSX macOS.  It uses virtually
   but not necessarily physically contiguous non-paged memory (locked
   in, present and won't get swapped out).  You can use it by
   uncommenting this section, adding some #includes, and setting up the
   appropriate defines above:

 *#define MORECORE osMoreCore
 *#define MORECORE_CONTIGUOUS 0

   There is also a shutdown routine that should somehow be called for
   cleanup upon program exit.

 *#define MAX_POOL_ENTRIES 100
 *#define MINIMUM_MORECORE_SIZE  (64 * 1024)
   static int next_os_pool;
   void *our_os_pools[MAX_POOL_ENTRIES];

   void *osMoreCore(int size)
   {
    void *ptr = 0;
    static void *sbrk_top = 0;

    if (size > 0)
    {
      if (size < MINIMUM_MORECORE_SIZE)
         size = MINIMUM_MORECORE_SIZE;
      if (CurrentExecutionLevel() == kTaskLevel)
         ptr = PoolAllocateResident(size + RM_PAGE_SIZE, 0);
      if (ptr == 0)
      {
        return (void *) MORECORE_FAILURE;
      }
      // save ptrs so they can be freed during cleanup
      our_os_pools[next_os_pool] = ptr;
      next_os_pool++;
      ptr = (void *) ((((unsigned long) ptr) + RM_PAGE_MASK) & ~RM_PAGE_MASK);
      sbrk_top = (char *) ptr + size;
      return ptr;
    }
    else if (size < 0)
    {
      // we don't currently support shrink behavior
      return (void *) MORECORE_FAILURE;
    }
    else
    {
      return sbrk_top;
    }
   }

   // cleanup any allocated memory pools
   // called as last thing before shutting down driver

   void osCleanupMem(void)
   {
    void **ptr;

    for (ptr = our_os_pools; ptr < &our_os_pools[MAX_POOL_ENTRIES]; ptr++)
      if (*ptr)
      {
         PoolDeallocate(*ptr);
 * ptr = 0;
      }
   }

 */


/* Helper code.  */

extern char **__libc_argv attribute_hidden;

static void
malloc_printerr (const char *str)
{
#if IS_IN (libc)
  __libc_message ("%s\n", str);
#else
  __libc_fatal (str);
#endif
  __builtin_unreachable ();
}

#if USE_TCACHE

static volatile int dummy_var;

static __attribute_noinline__ void
malloc_printerr_tail (const char *str)
{
  /* Ensure this cannot be a no-return function.  */
  if (dummy_var)
    return;
  malloc_printerr (str);
}
#endif /* USE_TCACHE */

#if IS_IN (libc)
/* We need a wrapper function for one of the additions of POSIX.  */
int
__posix_memalign (void **memptr, size_t alignment, size_t size)
{
  /* Test whether the SIZE argument is valid.  It must be a power of
     two multiple of sizeof (void *) (which must be either 4 or 8).  */
  if (alignment < sizeof (void *) || !powerof2 (alignment))
    return EINVAL;

  void *mem = _mid_memalign (alignment, size);

  if (mem == NULL)
    return ENOMEM;

  *memptr = mem;
  return 0;
}
#endif /* IS_IN (libc) */


int
__malloc_info (int options, FILE *fp)
{
  /* For now, at least.  */
  if (options != 0)
    return EINVAL;

  int n = 0;
  size_t total_nblocks;
  size_t total_avail = small_unused (&total_nblocks);
  size_t total_system = 0;
  size_t total_max_system = 0;
  size_t total_aspace = 0;
  size_t total_aspace_mprotect = 0;

  fputs ("<malloc version=\"1\">\n", fp);

  /* Iterate over all arenas currently in use.  */
  mstate ar_ptr = &main_arena;
  do
    {
      fprintf (fp, "<heap nr=\"%d\">\n<sizes>\n", n++);

      size_t nblocks = 0;
      size_t avail = 0;
      struct
      {
	size_t from;
	size_t to;
	size_t total;
	size_t count;
      } sizes[NBINS - 1];
#define nsizes (sizeof (sizes) / sizeof (sizes[0]))

      __libc_lock_lock (ar_ptr->mutex);

      /* Account for top chunk.  The top-most available chunk is
	 treated specially and is never in any bin. See "initial_top"
	 comments.  */
      avail = chunksize (ar_ptr->top);
      nblocks = 1;  /* Top always exists.  */

      mbinptr bin;
      struct malloc_chunk *r;

      for (size_t i = 1; i < NBINS; ++i)
	{
	  bin = bin_at (ar_ptr, i);
	  r = bin->fd;
	  sizes[i - 1].from = ~((size_t) 0);
	  sizes[i - 1].to = sizes[i - 1].total
					  = sizes[i - 1].count = 0;
	}
      for (struct line_node *l = line_successor (ar_ptr, NULL); l != NULL;
	   l = line_successor (ar_ptr, l))
	{
	  size_t size = chunksize (&l->chunk);
	  size_t i = largebin_index (size);
	  ++sizes[i - 1].count;
	  sizes[i - 1].total += size;
	  sizes[i - 1].from = MIN (sizes[i - 1].from, size);
	  sizes[i - 1].to = MAX (sizes[i - 1].to, size);
	}

      for (size_t i = 1; i < NBINS; ++i)
	{
	  bin = bin_at (ar_ptr, i);
	  r = bin->fd;
	  if (r != NULL)
	    while (r != bin)
	      {
		size_t r_size = chunksize_nomask (r);
		++sizes[i - 1].count;
		sizes[i - 1].total += r_size;
		sizes[i - 1].from
		  = MIN (sizes[i - 1].from, r_size);
		sizes[i - 1].to = MAX (sizes[i - 1].to,
						   r_size);

		r = r->fd;
	      }

	  if (sizes[i - 1].count == 0)
	    sizes[i - 1].from = 0;
	  nblocks += sizes[i - 1].count;
	  avail += sizes[i - 1].total;
	}

      size_t heap_size = 0;
      size_t heap_mprotect_size = 0;
      size_t heap_count = 0;
      if (ar_ptr != &main_arena)
	{
	  /* Iterate over the arena heaps from back to front.  */
	  heap_info *heap = heap_for_ptr (top (ar_ptr));
	  do
	    {
	      heap_size += heap->size;
	      heap_mprotect_size += heap->mprotect_size;
	      heap = heap->prev;
	      ++heap_count;
	    }
	  while (heap != NULL);
	}

      __libc_lock_unlock (ar_ptr->mutex);

      total_nblocks += nblocks;
      total_avail += avail;

      for (size_t i = 1; i < nsizes; ++i)
	if (sizes[i].count != 0)
	  fprintf (fp, "\
  <size from=\"%zu\" to=\"%zu\" total=\"%zu\" count=\"%zu\"/>\n",
		   sizes[i].from, sizes[i].to, sizes[i].total, sizes[i].count);

      if (sizes[0].count != 0)
	fprintf (fp, "\
  <unsorted from=\"%zu\" to=\"%zu\" total=\"%zu\" count=\"%zu\"/>\n",
		 sizes[0].from, sizes[0].to,
		 sizes[0].total, sizes[0].count);

      total_system += ar_ptr->system_mem;
      total_max_system += ar_ptr->max_system_mem;

      fprintf (fp,
	       "</sizes>\n"
	       "<total type=\"rest\" count=\"%zu\" size=\"%zu\"/>\n"
	       "<system type=\"current\" size=\"%zu\"/>\n"
	       "<system type=\"max\" size=\"%zu\"/>\n",
	        nblocks, avail, ar_ptr->system_mem, ar_ptr->max_system_mem);

      if (ar_ptr != &main_arena)
	{
	  fprintf (fp,
		   "<aspace type=\"total\" size=\"%zu\"/>\n"
		   "<aspace type=\"mprotect\" size=\"%zu\"/>\n"
		   "<aspace type=\"subheaps\" size=\"%zu\"/>\n",
		   heap_size, heap_mprotect_size, heap_count);
	  total_aspace += heap_size;
	  total_aspace_mprotect += heap_mprotect_size;
	}
      else
	{
	  fprintf (fp,
		   "<aspace type=\"total\" size=\"%zu\"/>\n"
		   "<aspace type=\"mprotect\" size=\"%zu\"/>\n",
		   ar_ptr->system_mem, ar_ptr->system_mem);
	  total_aspace += ar_ptr->system_mem;
	  total_aspace_mprotect += ar_ptr->system_mem;
	}

      fputs ("</heap>\n", fp);
      ar_ptr = ar_ptr->next;
    }
  while (ar_ptr != &main_arena);

  fprintf (fp,
	   "<total type=\"rest\" count=\"%zu\" size=\"%zu\"/>\n"
	   "<total type=\"mmap\" count=\"%d\" size=\"%zu\"/>\n"
	   "<system type=\"current\" size=\"%zu\"/>\n"
	   "<system type=\"max\" size=\"%zu\"/>\n"
	   "<aspace type=\"total\" size=\"%zu\"/>\n"
	   "<aspace type=\"mprotect\" size=\"%zu\"/>\n"
	   "</malloc>\n",
	   total_nblocks, MIN (total_avail, total_system),
	   mp_.n_mmaps, mp_.mmapped_mem,
	   total_system, total_max_system,
	   total_aspace, total_aspace_mprotect);

  return 0;
}

#if IS_IN (libc)
strong_alias (__libc_malloc, malloc)
strong_alias (__libc_realloc, realloc)
strong_alias (__libc_free, free)
weak_alias (__libc_calloc, calloc)
weak_alias (__libc_memalign, memalign)
weak_alias (__posix_memalign, posix_memalign)
weak_alias (__libc_valloc, valloc)
weak_alias (__libc_pvalloc, pvalloc)
weak_alias (__malloc_usable_size, malloc_usable_size)

weak_alias (__malloc_info, malloc_info)
weak_alias (__libc_mallinfo, mallinfo)
weak_alias (__libc_mallinfo2, mallinfo2)
weak_alias (__libc_mallopt, mallopt)
weak_alias (__malloc_stats, malloc_stats)
weak_alias (__malloc_trim, malloc_trim)
#endif /* IS_IN (libc) */

#if SHLIB_COMPAT (libc, GLIBC_2_0, GLIBC_2_26)
compat_symbol (libc, __libc_free, cfree, GLIBC_2_0);
#endif

/* ------------------------------------------------------------
   History:

   [see ftp://g.oswego.edu/pub/misc/malloc.c for the history of dlmalloc]

 */
/*
 * Local variables:
 * c-basic-offset: 2
 * End:
 */

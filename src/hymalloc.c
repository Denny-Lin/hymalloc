/* hymalloc: the malloc of the GNU C Library, with the release of idle
   free pages, built as a library of its own.  Preload it, or link
   with it, to replace the malloc of the C library.

   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>

   The malloc sources in glibc/ come from the glibc branch, see SOURCE
   there; compat/ provides what they take from the rest of glibc.
   small.c has the blocks of up to 64 KiB.  This file sets up malloc, which glibc does
   at startup, frees the cache and arena of each thread when it exits,
   which glibc does in its thread exit, and locks malloc across fork,
   which glibc does in fork.

   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include "malloc/malloc.c"
#include "sysdeps/unix/sysv/linux/hugepages.c"

#undef __libc_malloc
#undef __libc_free
#undef __libc_calloc
#undef __libc_realloc
#undef __libc_memalign
#undef __libc_valloc
#undef __libc_pvalloc
#undef __posix_memalign
#undef aligned_alloc
#undef free_sized
#undef free_aligned_sized

#include <limits.h>
#include <pthread.h>
#include <sched.h>
#include <string.h>
#include <sys/auxv.h>

#include "version.h"
#include "small.c"

#define HYMALLOC_EXPORT __attribute__ ((visibility ("default")))

size_t hymalloc_dl_pagesize;
int hymalloc_secure;

/* Who made the library and how to reach them.  It is printed when the
   library is run as a program, and kept in the file, so that strings(1)
   finds it.  */
static const char hymalloc_banner[] __attribute__ ((used)) =
  "hymalloc " HYMALLOC_VERSION ", the malloc of the GNU C Library with"
  " the release of idle free pages.\n"
  "Copyright (C) 2026 " HYMALLOC_AUTHOR " <" HYMALLOC_EMAIL ">.\n"
  "Based on the malloc of glibc 2.44,"
  " Copyright (C) 1996-2026 Free Software Foundation, Inc.\n"
  "This is free software under the GNU LGPL, version 2.1 or later;"
  " see the source for copying conditions.\n"
  "There is NO warranty; not even for MERCHANTABILITY or FITNESS FOR A"
  " PARTICULAR PURPOSE.\n"
  "\n"
  "Use it in place of the malloc of the C library:\n"
  "  LD_PRELOAD=/path/to/libhymalloc.so"
  " GLIBC_TUNABLES=glibc.malloc.trim_overhead=10 program\n"
  "trim_overhead is the time allowed for releasing idle memory, in tenths"
  " of a percent; the default is 10, 1%, and 0 turns it off.\n"
  "\n"
  "For bug reporting instructions, please see:\n"
  "<" HYMALLOC_URL "/issues>.\n";

/* Not with write, where a thread that is to be cancelled would end, with the
   error not reported and its locks not released.  */
static void
hymalloc_write (const char *s)
{
  size_t n = strlen (s);
  while (n > 0)
    {
      ssize_t w = syscall (SYS_write, STDERR_FILENO, s, n);
      if (w <= 0)
	break;
      s += w;
      n -= w;
    }
}

void
hymalloc_fatal (const char *message)
{
  hymalloc_write ("hymalloc: ");
  hymalloc_write (message);
  hymalloc_write ("\n");
  abort ();
}

/* Run as a program, as glibc does with libc.so.6, the library prints
   the banner.  The program interpreter comes from the Makefile, which
   takes the one of /bin/sh.  */
#ifndef HYMALLOC_INTERP
# if defined __aarch64__
#  define HYMALLOC_INTERP "/lib/ld-linux-aarch64.so.1"
# elif defined __x86_64__
#  define HYMALLOC_INTERP "/lib64/ld-linux-x86-64.so.2"
# endif
#endif
#ifdef HYMALLOC_INTERP
const char hymalloc_interp[] __attribute__ ((section (".interp"), used))
  = HYMALLOC_INTERP;
#endif

/* The entry point when the library is run as a program.  It is entered
   with the stack as the kernel sets it up, not as a function call.  */
#if defined __i386__ || defined __x86_64__
__attribute__ ((force_align_arg_pointer))
#endif
void __attribute__ ((noreturn, used))
hymalloc_main (void)
{
  size_t n = strlen (hymalloc_banner);
  const char *s = hymalloc_banner;
  while (n > 0)
    {
      ssize_t w = write (STDOUT_FILENO, s, n);
      if (w <= 0)
	break;
      s += w;
      n -= w;
    }
  _exit (0);
}

/* Tunables.  */

struct hymalloc_tunable
{
  const char *name;
  const char *alias;
  bool is_signed;
  intmax_t min;
  uintmax_t max;
  bool set;
  tunable_num_t value;
};

/* As the malloc tunables in elf/dl-tunables.list of glibc.  */
static struct hymalloc_tunable hymalloc_tunables[] =
{
  { "top_pad", "MALLOC_TOP_PAD_", false, 0, SIZE_MAX },
  { "perturb", "MALLOC_PERTURB_", true, 0, 0xff },
  { "mmap_threshold", "MALLOC_MMAP_THRESHOLD_", false, 0, SIZE_MAX },
  { "trim_threshold", "MALLOC_TRIM_THRESHOLD_", false, 0, SIZE_MAX },
  { "mmap_max", "MALLOC_MMAP_MAX_", true, 0, INT32_MAX },
  { "arena_max", "MALLOC_ARENA_MAX", false, 1, SIZE_MAX },
  { "arena_test", "MALLOC_ARENA_TEST", false, 1, SIZE_MAX },
  { "tcache_max", NULL, false, 0, SIZE_MAX },
  { "tcache_count", NULL, false, 0, SIZE_MAX },
  { "hugetlb", NULL, false, 0, SIZE_MAX },
  /* 1% unless set: in glibc the default is 0, which leaves malloc as it
     was, but a program loads this library to have memory released.
     TO LEARN: not wanted.  It is what the user allows the release to take, on
     any machine.  1000 is all of the time, so that more has no meaning.  */
  { "trim_overhead", NULL, true, 0, 1000, true, 10 },
};

static struct hymalloc_tunable *
hymalloc_tunable_find (const char *name, size_t len)
{
  for (size_t i = 0; i < sizeof hymalloc_tunables / sizeof hymalloc_tunables[0];
       i++)
    if (strlen (hymalloc_tunables[i].name) == len
	&& memcmp (hymalloc_tunables[i].name, name, len) == 0)
      return &hymalloc_tunables[i];
  return NULL;
}

/* Set T from the number in [S, END), if it is valid and in range.  As
   _dl_strtoul in glibc, which reads GLIBC_TUNABLES: blanks and a sign
   may come first, and 0x starts a hexadecimal number and 0 an octal
   one, so that a value means the same to the library as to glibc.  */
static void
hymalloc_tunable_parse (struct hymalloc_tunable *t, const char *s,
			const char *end)
{
  bool negative = false;
  uintmax_t value = 0;

  while (s < end && (*s == ' ' || *s == '\t'))
    s++;
  if (s < end && (*s == '-' || *s == '+'))
    {
      negative = *s == '-';
      s++;
    }
  if (s == end)
    return;
  unsigned int base = *s == '0' ? 8 : 10;
  if (end - s >= 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X'))
    {
      base = 16;
      s += 2;
    }
  if (s == end)
    return;
  for (; s < end; s++)
    {
      unsigned int digit;
      if (*s >= '0' && *s <= '9')
	digit = *s - '0';
      else if (base == 16 && *s >= 'a' && *s <= 'f')
	digit = *s - 'a' + 10;
      else if (base == 16 && *s >= 'A' && *s <= 'F')
	digit = *s - 'A' + 10;
      else
	return;
      if (digit >= base || value > (UINTMAX_MAX - digit) / base)
	return;
      value = value * base + digit;
    }

  /* As glibc, a negative value of an unsigned tunable wraps around:
     glibc.malloc.trim_threshold=-1 is SIZE_MAX, which turns off the
     trimming of the top of the heap.  */
  if (negative && t->is_signed)
    {
      if (value > (uintmax_t) INTMAX_MAX || -(intmax_t) value < t->min)
	return;
      t->value = -(intmax_t) value;
    }
  else
    {
      /* The unsigned tunables are of type size_t, and glibc converts
	 the negated number to that type before it checks the range, so
	 that -1 is SIZE_MAX also where size_t is 32 bits.  */
      if (negative)
	value = (size_t) -value;
      if (value > t->max || (t->min > 0 && value < (uintmax_t) t->min))
	return;
      t->value = (tunable_num_t) value;
    }
  t->set = true;
}

/* Read the environment.  As glibc, ignore it in programs that run with
   more privileges than their caller.  Entries in GLIBC_TUNABLES win over
   the MALLOC_* variables.  */
static void
hymalloc_tunables_init (void)
{
  if (hymalloc_secure)
    return;

  for (size_t i = 0; i < sizeof hymalloc_tunables / sizeof hymalloc_tunables[0];
       i++)
    {
      struct hymalloc_tunable *t = &hymalloc_tunables[i];
      const char *s = t->alias != NULL ? getenv (t->alias) : NULL;
      if (s != NULL)
	hymalloc_tunable_parse (t, s, s + strlen (s));
    }

  static const char prefix[] = "glibc.malloc.";
  const char *s = getenv ("GLIBC_TUNABLES");
  while (s != NULL && *s != '\0')
    {
      const char *end = strchr (s, ':');
      if (end == NULL)
	end = s + strlen (s);
      const char *eq = memchr (s, '=', end - s);
      if (eq != NULL && (size_t) (eq - s) > sizeof prefix - 1
	  && memcmp (s, prefix, sizeof prefix - 1) == 0)
	{
	  struct hymalloc_tunable *t
	    = hymalloc_tunable_find (s + sizeof prefix - 1,
				     eq - s - (sizeof prefix - 1));
	  if (t != NULL)
	    hymalloc_tunable_parse (t, eq + 1, end);
	}
      s = *end == ':' ? end + 1 : end;
    }
}

void
hymalloc_tunable_get (const char *name, tunable_callback_t callback)
{
  struct hymalloc_tunable *t = hymalloc_tunable_find (name, strlen (name));
  if (t != NULL && t->set)
    {
      tunable_val_t val = { .numval = t->value };
      callback (&val);
    }
}

bool
hymalloc_tunable_is_set (const char *name)
{
  struct hymalloc_tunable *t = hymalloc_tunable_find (name, strlen (name));
  return t != NULL && t->set;
}

/* Setting up.  */

/* 0 before the library is set up, 1 while it is, 2 after.  */
static int hymalloc_state;
static pthread_key_t hymalloc_key;
static bool hymalloc_has_key;

enum hymalloc_thread_state
{
  HYMALLOC_THREAD_NEW,
  HYMALLOC_THREAD_READY,
  HYMALLOC_THREAD_DETACH
};
static __thread enum hymalloc_thread_state hymalloc_thread_state
  attribute_tls_model_ie;

/* Locking malloc across fork.  glibc locks its malloc after all the
   fork handlers of the program have run, so that they can allocate.
   Handlers run in the reverse order of their registration, so these are
   registered as early as possible: when the library is loaded, which
   with -z initfirst is before the constructors of all other objects.
   Registered at the first call of malloc instead, they would run before
   a handler that a constructor had registered earlier, and fork would
   hang if that handler allocated.  Until malloc is set up, there is
   nothing to lock.

   Only one object can run its constructors first.  If the program also
   loads another object linked with -z initfirst, and its constructor
   registers a fork handler that allocates, that handler may run after
   these lock malloc, and fork in a program with several threads can
   hang.  Registering through an interposed __register_atfork would avoid
   that, but would depend on an internal interface of glibc; this is
   left as it is.

   More generally, glibc takes locks of its own in fork after the fork
   handlers have run: that of the list of fork handlers again after each
   handler, that of the NSS configuration, and those of the lists of
   stdio streams.  Its own malloc is locked after all of them, because
   code that holds one of them can call malloc (glibc bug 19431, fixed
   in 2.24 by that order).  The handlers here run before them.

   The lock of the list of all stdio streams, the one of bug 19431, is
   exported by glibc and recursive, so the prepare handler takes it
   before the arenas; fork then takes it once more.  In the parent glibc
   releases its own hold before the parent handler runs, which releases
   the other.  The child handler resets it: glibc does so too when the
   parent had several threads, and with one, it did not take it.

   The others are internal.  So in a program with several threads, if
   one thread forks while another holds one of them and waits for an
   arena, fork waits for that lock and the other thread for the arena:
   the two hang.  popen allocates the file actions of posix_spawn with
   the lock of its list of streams held, and pthread_atfork grows the
   list of fork handlers with its lock held, which fork releases while a
   handler runs.  The NSS configuration is read with its lock released.
   The window is the time from these handlers to the fork itself.

   Allocators that replace malloc the same way, such as jemalloc and the
   tcmalloc of gperftools, lock in a handler of pthread_atfork too.
   Locking after all the locks of glibc can only be done inside glibc, as
   in the glibc branch, so this is left as it is; the README lists it.  */

/* Exported by glibc since 2.2, not declared in its headers.  */
extern void _IO_list_lock (void);
extern void _IO_list_unlock (void);
extern void _IO_list_resetlock (void);

/* Whether the calling thread holds the locks of malloc for fork.  */
static __thread bool hymalloc_fork_locked attribute_tls_model_ie;

/* As in glibc, a program with one thread takes no lock.  Otherwise a signal
   handler that calls fork while the program is in fork or malloc_trim would
   wait for a lock that its own thread holds.  */
static void
hymalloc_fork_prepare (void)
{
  if (__atomic_load_n (&hymalloc_state, __ATOMIC_ACQUIRE) == 2
      && !SINGLE_THREAD_P)
    {
      _IO_list_lock ();
      __malloc_fork_lock_parent ();
      small_fork_lock ();
      hymalloc_fork_locked = true;
    }
}

static void
hymalloc_fork_parent (void)
{
  if (hymalloc_fork_locked)
    {
      hymalloc_fork_locked = false;
      small_fork_unlock ();
      __malloc_fork_unlock_parent ();
      _IO_list_unlock ();
    }
}

static void
hymalloc_fork_child (void)
{
  if (hymalloc_fork_locked)
    {
      hymalloc_fork_locked = false;
      small_fork_child ();
      __malloc_fork_unlock_child ();
      _IO_list_resetlock ();
    }
}

/* Called when the library is loaded, and when malloc is set up in case
   that comes first.  */
static void
hymalloc_register_fork (void)
{
  static int registered;
  if (__atomic_exchange_n (&registered, 1, __ATOMIC_ACQ_REL) == 0
      && pthread_atfork (hymalloc_fork_prepare, hymalloc_fork_parent,
			 hymalloc_fork_child) != 0)
    hymalloc_fatal ("cannot register the fork handlers");
}

static void __attribute__ ((constructor))
hymalloc_load (void)
{
  /* Avoid opening sysfs for the first time inside a large allocation.
     An earlier constructor can already have started another thread.  */
  int err = errno;
  atomic_store_relaxed (&mmap_thp_mode, __get_thp_mode ());
  __set_errno (err);
  hymalloc_register_fork ();
}

static void __attribute__ ((noinline, cold))
hymalloc_release_thread_arena (void)
{
  int err = errno;
  small_detach ();
  __malloc_arena_thread_freeres ();
  __set_errno (err);
}

static void
hymalloc_thread_exit (void *unused)
{
  (void) unused;
  /* A later destructor can allocate during the last TSD iteration.
     Detach after each of those allocations, since this destructor may
     not run again.  */
  hymalloc_thread_state = HYMALLOC_THREAD_DETACH;
  hymalloc_release_thread_arena ();
}

static void __attribute__ ((noinline, cold))
hymalloc_setup (void)
{
  int state = 0;
  if (!__atomic_compare_exchange_n (&hymalloc_state, &state, 1, 0,
				    __ATOMIC_ACQUIRE, __ATOMIC_ACQUIRE))
    {
      /* Another thread sets the library up; nothing in it calls malloc.  */
      while (__atomic_load_n (&hymalloc_state, __ATOMIC_ACQUIRE) != 2)
	sched_yield ();
      return;
    }

  hymalloc_dl_pagesize = getauxval (AT_PAGESZ);
  if (hymalloc_dl_pagesize == 0)
    hymalloc_dl_pagesize = sysconf (_SC_PAGESIZE);
  hymalloc_secure = getauxval (AT_SECURE) != 0;
  hymalloc_tunables_init ();
  __ptmalloc_init ();
  small_setup ();
  hymalloc_has_key = pthread_key_create (&hymalloc_key, hymalloc_thread_exit) == 0;
  __atomic_store_n (&hymalloc_state, 2, __ATOMIC_RELEASE);

  /* Normally done when the library was loaded.  pthread_atfork can call
     malloc, so this comes once malloc works.  */
  hymalloc_register_fork ();

  /* With HYMALLOC_VERBOSE set, say that the library is in use.  */
  const char *verbose = hymalloc_secure ? NULL : getenv ("HYMALLOC_VERBOSE");
  if (verbose != NULL && *verbose != '\0' && strcmp (verbose, "0") != 0)
    {
      char line[256];
      snprintf (line, sizeof line,
		"hymalloc " HYMALLOC_VERSION " by " HYMALLOC_AUTHOR " <"
		HYMALLOC_EMAIL ">, " HYMALLOC_URL ": release budget %d.%d%%\n",
		mp_.trim_overhead / 10, mp_.trim_overhead % 10);
      hymalloc_write (line);
    }
}

static bool __attribute__ ((noinline, cold))
hymalloc_thread_setup (void)
{
  if (hymalloc_thread_state == HYMALLOC_THREAD_DETACH)
    return false;

  int err = errno;
  /* pthread_setspecific can allocate, so allow it to reenter malloc.  */
  hymalloc_thread_state = HYMALLOC_THREAD_READY;
  if (__atomic_load_n (&hymalloc_state, __ATOMIC_ACQUIRE) != 2)
    hymalloc_setup ();
  /* Use the exit path if no destructor can be installed for this thread.  */
  if (!hymalloc_has_key || pthread_setspecific (hymalloc_key, (void *) 1) != 0)
    hymalloc_thread_exit (NULL);
  __set_errno (err);
  return hymalloc_thread_state == HYMALLOC_THREAD_READY;
}

static inline bool
hymalloc_thread_enter (void)
{
  if (__glibc_unlikely (hymalloc_thread_state != HYMALLOC_THREAD_READY))
    return hymalloc_thread_setup ();
  return true;
}

/* When no thread destructor is pending, release any arena acquired by
   this allocation before returning the result to the caller.  */
#define HYMALLOC_RETURN_ALLOCATION(call)				      \
  do {									      \
    if (__glibc_unlikely (!hymalloc_thread_enter ()))		      \
      {									      \
	__auto_type result = (call);					      \
	hymalloc_release_thread_arena ();				      \
	return result;							      \
      }								      \
    return (call);							      \
  } while (0)

/* The same for a call that returns a block of SIZE.  If there is no memory for
   it, that which small.c keeps of other sizes can be enough.  */
#define HYMALLOC_RETURN_BLOCK(size, call)				      \
  do {									      \
    bool stays = hymalloc_thread_enter ();				      \
    void *block = (call);						      \
    if (__glibc_unlikely (block == NULL) && errno == ENOMEM		      \
	&& (size) <= PTRDIFF_MAX)					      \
      {									      \
	small_give_back ();						      \
	block = (call);							      \
      }									      \
    if (__glibc_unlikely (!stays))					      \
      hymalloc_release_thread_arena ();					      \
    return block;							      \
  } while (0)

/* The public functions.  What malloc, free and calloc rarely do is in functions
   of its own, so that they need no stack frame otherwise.  */

static void * __attribute_noinline__
hymalloc_malloc_rest (size_t bytes)
{
  if (bytes - 1 < SMALL_MAX)
    {
      void *mem = small_malloc_slow (small_class (bytes));
      if (__glibc_likely (mem != NULL))
	return mem;
    }
  HYMALLOC_RETURN_BLOCK (bytes, hymalloc_glibc_malloc (bytes));
}

static void __attribute_noinline__
hymalloc_free_rest (void *mem)
{
  if (mem == NULL)
    return;
  hymalloc_thread_enter ();
  hymalloc_glibc_free (mem);
  if (__glibc_unlikely (--small_skips < 0))
    small_release_idle (NULL);
}

static void * __attribute_noinline__
hymalloc_calloc_rest (size_t n, size_t elem_size)
{
  size_t bytes;
  if (__builtin_mul_overflow (n, elem_size, &bytes))
    bytes = SIZE_MAX;
  else if (bytes - 1 < SMALL_MAX)
    {
      void *mem = small_malloc_slow (small_class (bytes));
      if (__glibc_likely (mem != NULL))
	return memset (mem, 0, small_round (bytes));
    }
  HYMALLOC_RETURN_BLOCK (bytes, hymalloc_glibc_calloc (n, elem_size));
}

HYMALLOC_EXPORT void *
malloc (size_t bytes)
{
  if (__glibc_likely (bytes - 1 < SMALL_MAX))
    {
      void *mem = small_malloc (small_class (bytes));
      if (__glibc_likely (mem != NULL))
	return mem;
    }
  return hymalloc_malloc_rest (bytes);
}

HYMALLOC_EXPORT void
free (void *mem)
{
  unsigned int kind = small_kind_of (mem);
  if (__glibc_likely (kind != 0))
    return small_free (mem, kind - 1);
  return hymalloc_free_rest (mem);
}

HYMALLOC_EXPORT void *
calloc (size_t n, size_t elem_size)
{
  size_t bytes;
  if (__glibc_likely (!__builtin_mul_overflow (n, elem_size, &bytes)
		      && bytes - 1 < SMALL_MAX))
    {
      void *mem = small_malloc (small_class (bytes));
      if (__glibc_likely (mem != NULL))
	return memset (mem, 0, small_round (bytes));
    }
  return hymalloc_calloc_rest (n, elem_size);
}

HYMALLOC_EXPORT void *
realloc (void *oldmem, size_t bytes)
{
  if (oldmem == NULL)
    return malloc (bytes);
  unsigned int kind = small_kind_of (oldmem);
  if (kind != 0)
    {
      if (bytes != 0)
	return small_realloc (oldmem, kind, bytes);
      small_free (oldmem, kind - 1);
      return NULL;
    }
  if (bytes == 0)
    HYMALLOC_RETURN_ALLOCATION (hymalloc_glibc_realloc (oldmem, bytes));
  HYMALLOC_RETURN_BLOCK (bytes, hymalloc_glibc_realloc (oldmem, bytes));
}

HYMALLOC_EXPORT void *
reallocarray (void *oldmem, size_t nmemb, size_t elem_size)
{
  size_t bytes;
  if (__builtin_mul_overflow (nmemb, elem_size, &bytes))
    {
      __set_errno (ENOMEM);
      return NULL;
    }
  return realloc (oldmem, bytes);
}

HYMALLOC_EXPORT void *
memalign (size_t alignment, size_t bytes)
{
  if (bytes - 1 < SMALL_MAX)
    {
      void *mem = small_memalign (alignment, bytes);
      if (mem != NULL)
	return mem;
    }
  HYMALLOC_RETURN_BLOCK (bytes,
			 hymalloc_glibc_memalign (alignment, bytes));
}

HYMALLOC_EXPORT int
posix_memalign (void **memptr, size_t alignment, size_t size)
{
  if (size - 1 < SMALL_MAX && alignment >= sizeof (void *))
    {
      void *mem = small_memalign (alignment, size);
      if (mem != NULL)
	{
	  *memptr = mem;
	  return 0;
	}
    }
  bool stays = hymalloc_thread_enter ();
  int result = hymalloc_glibc_posix_memalign (memptr, alignment, size);
  if (__glibc_unlikely (result == ENOMEM) && size <= PTRDIFF_MAX)
    {
      small_give_back ();
      result = hymalloc_glibc_posix_memalign (memptr, alignment, size);
    }
  if (__glibc_unlikely (!stays))
    hymalloc_release_thread_arena ();
  return result;
}

HYMALLOC_EXPORT void *
aligned_alloc (size_t alignment, size_t bytes)
{
  if (bytes - 1 < SMALL_MAX)
    {
      void *mem = small_memalign (alignment, bytes);
      if (mem != NULL)
	return mem;
    }
  HYMALLOC_RETURN_BLOCK (bytes,
			 hymalloc_glibc_aligned_alloc (alignment, bytes));
}

HYMALLOC_EXPORT void *
valloc (size_t bytes)
{
  HYMALLOC_RETURN_BLOCK (bytes, hymalloc_glibc_valloc (bytes));
}

HYMALLOC_EXPORT void *
pvalloc (size_t bytes)
{
  HYMALLOC_RETURN_BLOCK (bytes, hymalloc_glibc_pvalloc (bytes));
}

HYMALLOC_EXPORT void
free_sized (void *mem, size_t size)
{
  (void) size;
  free (mem);
}

HYMALLOC_EXPORT void
free_aligned_sized (void *mem, size_t alignment, size_t size)
{
  (void) alignment;
  (void) size;
  free (mem);
}

HYMALLOC_EXPORT size_t
malloc_usable_size (void *mem)
{
  unsigned int kind = small_kind_of (mem);
  if (kind != 0)
    return small_size (kind);
  hymalloc_thread_enter ();
  return __malloc_usable_size (mem);
}

HYMALLOC_EXPORT int
malloc_trim (size_t pad)
{
  hymalloc_thread_enter ();
  bool released = small_trim ();
  return __malloc_trim (pad) | released;
}

HYMALLOC_EXPORT int
mallopt (int param, int value)
{
  hymalloc_thread_enter ();
  int result = __libc_mallopt (param, value);
  /* Have the next blocks of this thread filled.  Other threads notice it when
     they need more blocks.  */
  if (perturb_byte != 0)
    small_detach ();
  return result;
}

HYMALLOC_EXPORT struct mallinfo
mallinfo (void)
{
  hymalloc_thread_enter ();
  return __libc_mallinfo ();
}

HYMALLOC_EXPORT struct mallinfo2
mallinfo2 (void)
{
  hymalloc_thread_enter ();
  return __libc_mallinfo2 ();
}

HYMALLOC_EXPORT void
malloc_stats (void)
{
  hymalloc_thread_enter ();
  __malloc_stats ();
}

HYMALLOC_EXPORT int
malloc_info (int options, FILE *fp)
{
  hymalloc_thread_enter ();
  return __malloc_info (options, fp);
}

/* The names under which glibc exports its entry points, which some
   programs and libraries call directly.  */
#define HYMALLOC_ALIAS(name, aliasname) \
  extern __typeof (name) aliasname \
    __attribute__ ((alias (#name), visibility ("default")));
HYMALLOC_ALIAS (malloc, __libc_malloc)
HYMALLOC_ALIAS (free, __libc_free)
HYMALLOC_ALIAS (calloc, __libc_calloc)
HYMALLOC_ALIAS (realloc, __libc_realloc)
HYMALLOC_ALIAS (memalign, __libc_memalign)
HYMALLOC_ALIAS (valloc, __libc_valloc)
HYMALLOC_ALIAS (pvalloc, __libc_pvalloc)
HYMALLOC_ALIAS (posix_memalign, __posix_memalign)

#include "cxx.c"

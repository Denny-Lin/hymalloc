/* The operators new and delete of C++.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   Those of the C++ library call malloc and free, and those for arrays and with
   a size call the plain ones, so that new [] and delete [] go through three
   functions of two libraries.  These do the same in one.  All are here, so that
   no block comes from one library and is freed by another if the program is
   linked with a library that has its own.

   A program can replace any of them, and so can a library that the dynamic linker
   looks at before this one.  The others then have to call that one, as the C++
   standard says: they are left to the C++ library if a plain one is not the one
   of this file.  This file is only included by hymalloc.c.  */

#include <dlfcn.h>
#include <link.h>

/* struct std::nothrow_t is empty and passed by reference.  */
typedef const void *cxx_nothrow_t;

/* Define NAME, which C++ calls SYMBOL.  NAME##_seen is the one that other
   libraries and the program see, which the dynamic linker fills in, and
   NAME##_here the one of this file.  Without weak, some compilers fill in the
   one of this file themselves.  The Makefile looks whether they are left to the
   dynamic linker.  Nobody writes to that section after it, so that no data that
   changes shares a cache line with them.  */
#define CXX_DECLARE(result, name, symbol, ...)				      \
  HYMALLOC_EXPORT __attribute__ ((weak)) result name (__VA_ARGS__)	      \
    __asm__ (symbol);							      \
  extern __typeof (name) name##_here					      \
    __attribute__ ((alias (symbol), visibility ("hidden")));		      \
  static __typeof (name) *const volatile name##_seen			      \
    __attribute__ ((section (".data.rel.ro"))) = name;

CXX_DECLARE (void *, cxx_new, "_Znwm", size_t)
CXX_DECLARE (void *, cxx_new_array, "_Znam", size_t)
CXX_DECLARE (void, cxx_delete, "_ZdlPv", void *)
CXX_DECLARE (void, cxx_delete_array, "_ZdaPv", void *)
CXX_DECLARE (void *, cxx_new_aligned, "_ZnwmSt11align_val_t", size_t, size_t)
CXX_DECLARE (void *, cxx_new_array_aligned, "_ZnamSt11align_val_t", size_t,
	     size_t)
CXX_DECLARE (void, cxx_delete_aligned, "_ZdlPvSt11align_val_t", void *, size_t)
CXX_DECLARE (void, cxx_delete_array_aligned, "_ZdaPvSt11align_val_t", void *,
	     size_t)

/* Return true if the program has its own NAME.  */
#define CXX_REPLACED(name) __glibc_unlikely (name##_seen != name##_here)

/* Return the function that LIBRARY calls SYMBOL if it is not one of this file,
   or NULL.  */
static void *
cxx_find (void *library, const char *symbol)
{
  Dl_info found, here;
  void *f = dlsym (library, symbol);
  if (f != NULL && dladdr (f, &found) != 0
      && dladdr (cxx_find, &here) != 0 && found.dli_fbase == here.dli_fbase)
    f = NULL;
  return f;
}

/* The function that the C++ library calls SYMBOL, or NULL.  First the one that
   the program would use without this library.  Only that is sure not to call
   this library again, since the program can have one that calls the next one.
   But a library of the program can have the C++ library in itself, or have one
   that no other sees.  So look then at what the library with the address CALLER
   uses, which is NULL if it does not matter.  And last, if OTHER, at a C++
   library that only others may use.  */
static void * __attribute_noinline__
cxx_next (const char *symbol, void *caller, bool other)
{
  static const char *const names[] = { "libstdc++.so.6", "libc++.so.1" };
  Dl_info info;
  struct link_map *map;
  int err = errno;
  void *f = cxx_find (RTLD_NEXT, symbol);
  if (f == NULL && caller != NULL
      && dladdr1 (caller, &info, (void **) &map, RTLD_DL_LINKMAP) != 0)
    {
      void *library = dlopen (map->l_name, RTLD_LAZY | RTLD_NOLOAD);
      if (library != NULL)
	{
	  f = cxx_find (library, symbol);
	  dlclose (library);
	}
    }
  for (int i = 0; other && i < 2 && f == NULL; i++)
    {
      void *library = dlopen (names[i], RTLD_LAZY | RTLD_NOLOAD);
      if (library != NULL)
	{
	  f = cxx_find (library, symbol);
	  /* Without CALLER, the function is remembered, so keep the library.  */
	  if (caller != NULL || f == NULL)
	    dlclose (library);
	}
    }
  __set_errno (err);
  return f;
}

/* Throw std::bad_alloc.  It returns as malloc only so that the compiler can jump
   to these functions.  */
static void * __attribute_noinline__
cxx_throw (void *caller)
{
  /* Not of another library than the one that CALLER uses: that one has to catch
     it, and can have its own way to do so.  */
  void *f = cxx_next ("_ZSt17__throw_bad_allocv", caller, false);
  if (f != NULL)
    return ((void *(*) (void)) f) ();
  /* Not all have that one.  But new of all throws if there is no handler and the
     size is one that no program can have.  */
  f = cxx_next ("_Znwm", caller, true);
  if (f == NULL)
    {
      /* The program can have the C++ library in itself, where dlsym finds
	 nothing.  An exception of another one has the same type.  */
      void *library = dlopen ("libstdc++.so.6", RTLD_LAZY);
      if (library != NULL)
	f = dlsym (library, "_Znwm");
    }
  if (f == NULL)
    __libc_fatal ("operator new: no memory and no C++ library\n");
  /* TO LEARN: not possible, no object can have more than PTRDIFF_MAX bytes on
     any machine, and malloc knows that without asking the system.  Not the
     largest number, so that it stays large if that new adds some bytes.  */
  return ((void *(*) (size_t)) f) ((size_t) PTRDIFF_MAX + 1);
}

/* The handler of the program for this, or NULL.  */
typedef void cxx_handler_f (void);
static cxx_handler_f * __attribute_noinline__
cxx_handler (void *caller)
{
  void *f = cxx_next ("_ZSt15get_new_handlerv", caller, true);
  return f != NULL ? ((cxx_handler_f *(*) (void)) f) () : NULL;
}

/* Without memory, do as the C++ library: call the handler of the program and try
   again, or throw if there is none.  Its new is not called for that, since the
   program can have another library whose new finds memory, and delete would not
   know that block.  ALIGNMENT is 0 if none is asked for.  */
static void * __attribute_noinline__
cxx_new_rest (size_t bytes, size_t alignment, void *caller)
{
  for (;;)
    {
      void *mem = (alignment == 0 ? hymalloc_malloc_rest (bytes)
		   : memalign (alignment, bytes));
      if (__glibc_likely (mem != NULL))
	return mem;
      cxx_handler_f *handler = cxx_handler (caller);
      if (handler == NULL)
	return cxx_throw (caller);
      handler ();
    }
}

static __always_inline void *
cxx_new_inline (size_t bytes)
{
  if (__glibc_likely (bytes - 1 < SMALL_MAX))
    {
      void *mem = small_malloc (small_class (bytes));
      if (__glibc_likely (mem != NULL))
	return mem;
    }
  return cxx_new_rest (bytes, 0, __builtin_return_address (0));
}

static __always_inline void
cxx_delete_inline (void *mem)
{
  unsigned int kind = small_kind_of (mem);
  if (__glibc_likely (kind != 0))
    return small_free (mem, kind - 1);
  return hymalloc_free_rest (mem);
}

void *
cxx_new (size_t bytes)
{
  return cxx_new_inline (bytes);
}

void *
cxx_new_array (size_t bytes)
{
  if (CXX_REPLACED (cxx_new))
    return cxx_new_seen (bytes);
  return cxx_new_inline (bytes);
}

void
cxx_delete (void *mem)
{
  cxx_delete_inline (mem);
}

void
cxx_delete_array (void *mem)
{
  if (CXX_REPLACED (cxx_delete))
    return cxx_delete_seen (mem);
  cxx_delete_inline (mem);
}

HYMALLOC_EXPORT void cxx_delete_sized (void *, size_t) __asm__ ("_ZdlPvm");
void
cxx_delete_sized (void *mem, size_t bytes)
{
  if (CXX_REPLACED (cxx_delete))
    return cxx_delete_seen (mem);
  cxx_delete_inline (mem);
}

HYMALLOC_EXPORT void cxx_delete_array_sized (void *, size_t)
  __asm__ ("_ZdaPvm");
void
cxx_delete_array_sized (void *mem, size_t bytes)
{
  if (CXX_REPLACED (cxx_delete_array))
    return cxx_delete_array_seen (mem);
  return cxx_delete_array_here (mem);
}

/* Those that do not throw.  If the program has its own new, or a handler to call
   without memory, the one of the C++ library has to catch their exceptions.  */

typedef void *cxx_new_nothrow_f (size_t, cxx_nothrow_t);
typedef void *cxx_new_aligned_nothrow_f (size_t, size_t, cxx_nothrow_t);

/* That one, or NULL.  It is looked up only once, since that takes time, and here
   and not when this library is loaded: then the C library has not started, and
   nor has a library that has its own dlsym.  In *FOUND, which is atomic, it is a
   function of this file if there is none.  */
static void * __attribute_noinline__
cxx_nothrow_find (void **found, const char *symbol)
{
  void *f = atomic_load_relaxed (found);
  if (f == NULL)
    {
      f = cxx_next (symbol, NULL, true);
      if (f == NULL)
	f = cxx_nothrow_find;
      atomic_store_relaxed (found, f);
    }
  return f != cxx_nothrow_find ? f : NULL;
}

#define CXX_NEW_NOTHROW(name, symbol, replaced, plain)			      \
  HYMALLOC_EXPORT void *name (size_t, cxx_nothrow_t) __asm__ (symbol);	      \
  void *								      \
  name (size_t bytes, cxx_nothrow_t tag)				      \
  {									      \
    static void *found;							      \
    cxx_new_nothrow_f *next;						      \
    if (replaced)							      \
      {									      \
	next = cxx_nothrow_find (&found, symbol);			      \
	return next != NULL ? next (bytes, tag) : plain##_seen (bytes);	      \
      }									      \
    void *mem = malloc (bytes);						      \
    if (__glibc_likely (mem != NULL)					      \
	|| cxx_handler (__builtin_return_address (0)) == NULL)		      \
      return mem;							      \
    next = cxx_next (symbol, __builtin_return_address (0), true);	      \
    return next != NULL ? next (bytes, tag) : NULL;			      \
  }
CXX_NEW_NOTHROW (cxx_new_nothrow, "_ZnwmRKSt9nothrow_t",
		 CXX_REPLACED (cxx_new), cxx_new)
CXX_NEW_NOTHROW (cxx_new_array_nothrow, "_ZnamRKSt9nothrow_t",
		 CXX_REPLACED (cxx_new) || CXX_REPLACED (cxx_new_array),
		 cxx_new_array)

#define CXX_DELETE_NOTHROW(name, symbol, plain)				      \
  HYMALLOC_EXPORT void name (void *, cxx_nothrow_t) __asm__ (symbol);	      \
  void									      \
  name (void *mem, cxx_nothrow_t tag)					      \
  {									      \
    plain##_seen (mem);							      \
  }
CXX_DELETE_NOTHROW (cxx_delete_nothrow, "_ZdlPvRKSt9nothrow_t", cxx_delete)
CXX_DELETE_NOTHROW (cxx_delete_array_nothrow, "_ZdaPvRKSt9nothrow_t",
		    cxx_delete_array)

/* Those with an alignment, which is a power of 2.  */

static __always_inline void *
cxx_new_aligned_inline (size_t bytes, size_t alignment)
{
  return cxx_new_rest (bytes, alignment, __builtin_return_address (0));
}

void *
cxx_new_aligned (size_t bytes, size_t alignment)
{
  return cxx_new_aligned_inline (bytes, alignment);
}

void *
cxx_new_array_aligned (size_t bytes, size_t alignment)
{
  if (CXX_REPLACED (cxx_new_aligned))
    return cxx_new_aligned_seen (bytes, alignment);
  return cxx_new_aligned_inline (bytes, alignment);
}

#define CXX_NEW_ALIGNED_NOTHROW(name, symbol, replaced, plain)		      \
  HYMALLOC_EXPORT void *name (size_t, size_t, cxx_nothrow_t)		      \
    __asm__ (symbol);							      \
  void *								      \
  name (size_t bytes, size_t alignment, cxx_nothrow_t tag)		      \
  {									      \
    static void *found;							      \
    cxx_new_aligned_nothrow_f *next;					      \
    if (replaced)							      \
      {									      \
	next = cxx_nothrow_find (&found, symbol);			      \
	return (next != NULL ? next (bytes, alignment, tag)		      \
		: plain##_seen (bytes, alignment));			      \
      }									      \
    void *mem = memalign (alignment, bytes);				      \
    if (__glibc_likely (mem != NULL)					      \
	|| cxx_handler (__builtin_return_address (0)) == NULL)		      \
      return mem;							      \
    next = cxx_next (symbol, __builtin_return_address (0), true);	      \
    return next != NULL ? next (bytes, alignment, tag) : NULL;		      \
  }
CXX_NEW_ALIGNED_NOTHROW (cxx_new_aligned_nothrow,
			 "_ZnwmSt11align_val_tRKSt9nothrow_t",
			 CXX_REPLACED (cxx_new_aligned), cxx_new_aligned)
CXX_NEW_ALIGNED_NOTHROW (cxx_new_array_aligned_nothrow,
			 "_ZnamSt11align_val_tRKSt9nothrow_t",
			 CXX_REPLACED (cxx_new_aligned)
			 || CXX_REPLACED (cxx_new_array_aligned),
			 cxx_new_array_aligned)

void
cxx_delete_aligned (void *mem, size_t alignment)
{
  free (mem);
}

void
cxx_delete_array_aligned (void *mem, size_t alignment)
{
  cxx_delete_aligned_seen (mem, alignment);
}

#define CXX_DELETE_ALIGNED_MORE(name, symbol, type, plain)		      \
  HYMALLOC_EXPORT void name type __asm__ (symbol);			      \
  void									      \
  name type								      \
  {									      \
    plain##_seen (mem, alignment);					      \
  }
CXX_DELETE_ALIGNED_MORE (cxx_delete_aligned_sized, "_ZdlPvmSt11align_val_t",
			 (void *mem, size_t bytes, size_t alignment),
			 cxx_delete_aligned)
CXX_DELETE_ALIGNED_MORE (cxx_delete_array_aligned_sized,
			 "_ZdaPvmSt11align_val_t",
			 (void *mem, size_t bytes, size_t alignment),
			 cxx_delete_array_aligned)
CXX_DELETE_ALIGNED_MORE (cxx_delete_aligned_nothrow,
			 "_ZdlPvSt11align_val_tRKSt9nothrow_t",
			 (void *mem, size_t alignment, cxx_nothrow_t tag),
			 cxx_delete_aligned)
CXX_DELETE_ALIGNED_MORE (cxx_delete_array_aligned_nothrow,
			 "_ZdaPvSt11align_val_tRKSt9nothrow_t",
			 (void *mem, size_t alignment, cxx_nothrow_t tag),
			 cxx_delete_array_aligned)

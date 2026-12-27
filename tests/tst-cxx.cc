/* The operators new and delete of the library: each kind works, they are not
   those of the C++ library, and without memory that one decides.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <initializer_list>
#include <new>
#include <dlfcn.h>
#include <malloc.h>
#include <string.h>
#include <unistd.h>
#define CHECK(x) do { if (!(x)) { fprintf (stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit (1); } } while (0)

static int handled;
static void handler () { if (++handled == 3) std::set_new_handler (nullptr); }
template <class F> static bool throws (F f)
{
  handled = 0; std::set_new_handler (handler);
  try { f (); } catch (const std::bad_alloc &) { return handled == 3; }
  return false;
}
static bool in_library (void *f)
{
  Dl_info i, m;
  return dladdr (f, &i) != 0 && dladdr (dlsym (RTLD_DEFAULT, "malloc"), &m) != 0 && i.dli_fbase == m.dli_fbase;
}

// Each kind of delete really frees.
static size_t used () { struct mallinfo2 m = mallinfo2 (); return m.uordblks + m.hblkhd; }
static void bounded ()
{
  std::align_val_t v { 64 };
  for (size_t s : { 1000ul, 100000ul })
    {
      size_t before = used ();
      for (int i = 0; i < 20000; i++)
	{
	  ::operator delete (::operator new (s)); ::operator delete (::operator new (s), s);
	  ::operator delete[] (::operator new[] (s)); ::operator delete[] (::operator new[] (s), s);
	  ::operator delete (::operator new (s, std::nothrow), std::nothrow);
	  ::operator delete[] (::operator new[] (s, std::nothrow), std::nothrow);
	  ::operator delete (::operator new (s, v), v); ::operator delete (::operator new (s, v), s, v);
	  ::operator delete[] (::operator new[] (s, v), v); ::operator delete[] (::operator new[] (s, v), s, v);
	  ::operator delete (::operator new (s, v, std::nothrow), v, std::nothrow);
	  ::operator delete[] (::operator new[] (s, v, std::nothrow), v, std::nothrow);
	}
      // One of the twelve that frees nothing would need 20 MB or more.
      CHECK (used () < before + (8 << 20));
    }
}

int main ()
{
  alarm (300);
  bounded ();
  void *(*n) (size_t) = ::operator new; void *(*na) (size_t) = ::operator new[];
  void (*d) (void *) = ::operator delete; void (*ds) (void *, size_t) = ::operator delete;
#ifndef NOPIE
  // Else these are addresses in the program.
  CHECK (in_library (reinterpret_cast<void *> (n)) && in_library (reinterpret_cast<void *> (na)) && in_library (reinterpret_cast<void *> (d)) && in_library (reinterpret_cast<void *> (ds)));
#endif

  for (size_t s : { 0ul, 1ul, 16ul, 100ul, 1024ul, 5000ul, 65536ul, 65537ul, 300000ul })
    for (int i = 0; i < 40; i++)
      {
	auto use = [s] (void *p) { CHECK (p != nullptr && (uintptr_t) p % 16 == 0 && malloc_usable_size (p) >= s); memset (p, 1, s); return p; };
	::operator delete (use (::operator new (s)));
	::operator delete (use (::operator new (s)), s);
	::operator delete[] (use (::operator new[] (s)));
	::operator delete[] (use (::operator new[] (s)), s);
	::operator delete (use (::operator new (s, std::nothrow)), std::nothrow);
	::operator delete[] (use (::operator new[] (s, std::nothrow)), std::nothrow);
	for (size_t a : { 32ul, 64ul, 4096ul, 65536ul, 1048576ul })
	  {
	    std::align_val_t v { a };
	    auto usea = [s, a, use] (void *p) { CHECK ((uintptr_t) p % a == 0); return use (p); };
	    if (a > 4096 && i > 3) break;
	    ::operator delete (usea (::operator new (s, v)), v);
	    ::operator delete (usea (::operator new (s, v)), s, v);
	    ::operator delete[] (usea (::operator new[] (s, v)), v);
	    ::operator delete[] (usea (::operator new[] (s, v)), s, v);
	    ::operator delete (usea (::operator new (s, v, std::nothrow)), v, std::nothrow);
	    ::operator delete[] (usea (::operator new[] (s, v, std::nothrow)), v, std::nothrow);
	  }
      }
  ::operator delete (nullptr); ::operator delete[] (nullptr); ::operator delete (nullptr, 5ul); ::operator delete[] (nullptr, 5ul);
  ::operator delete (nullptr, std::align_val_t (64)); ::operator delete (nullptr, std::nothrow);

  volatile size_t much = SIZE_MAX - 100;
  std::align_val_t v { 64 };
  CHECK (throws ([much] { ::operator delete (::operator new (much)); }));
  CHECK (throws ([much] { ::operator delete[] (::operator new[] (much)); }));
  CHECK (throws ([much, v] { ::operator delete (::operator new (much, v), v); }));
  CHECK (throws ([much, v] { ::operator delete[] (::operator new[] (much, v), v); }));
  std::set_new_handler (handler); handled = 0;
  CHECK (::operator new (much, std::nothrow) == nullptr && handled == 3);
  std::set_new_handler (handler); handled = 0;
  CHECK (::operator new[] (much, std::nothrow) == nullptr && handled == 3);
  std::set_new_handler (handler); handled = 0;
  CHECK (::operator new (much, v, std::nothrow) == nullptr && handled == 3);
  std::set_new_handler (handler); handled = 0;
  CHECK (::operator new[] (much, v, std::nothrow) == nullptr && handled == 3);
}

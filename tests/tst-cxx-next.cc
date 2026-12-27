/* A program whose own new and delete call the next ones, as those that count do.
   Without memory it has to get the exception.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <dlfcn.h>
#include <sys/resource.h>
#include <unistd.h>
#define CHECK(x) do { if (!(x)) { fprintf (stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit (1); } } while (0)
static int news, deletes, handled;
void *operator new (size_t n) { news++; return ((void *(*) (size_t)) dlsym (RTLD_NEXT, "_Znwm")) (n); }
void operator delete (void *p) noexcept { deletes++; ((void (*) (void *)) dlsym (RTLD_NEXT, "_ZdlPv")) (p); }
template <class F> static bool throws (F f)
{
  handled = 0; std::set_new_handler ([] { handled++; std::set_new_handler (nullptr); });
  try { f (); } catch (const std::bad_alloc &) { return handled == 1; }
  return false;
}
int main ()
{
  alarm (60);
  void *volatile p = ::operator new (10); ::operator delete (p);
  p = ::operator new[] (10); ::operator delete[] (p);
  p = ::operator new[] (10, std::nothrow); ::operator delete[] (p);
  CHECK (news == 3 && deletes == 3);
  volatile size_t much = SIZE_MAX - 100;
  CHECK (throws ([&] { p = ::operator new (much); }));
  CHECK (throws ([&] { p = ::operator new[] (much); }));
  CHECK (::operator new (much, std::nothrow) == nullptr && ::operator new[] (much, std::nothrow) == nullptr);
  // A handler that makes room: the block is one of this library.
  static void *reserve = malloc (64 << 20);
  struct rlimit old, limit;
  getrlimit (RLIMIT_AS, &old); limit = old;
  FILE *f = fopen ("/proc/self/statm", "r"); unsigned long pages = 0;
  CHECK (reserve != nullptr && f != nullptr && fscanf (f, "%lu", &pages) == 1); fclose (f);
  limit.rlim_cur = pages * sysconf (_SC_PAGESIZE) + (8 << 20);
  CHECK (setrlimit (RLIMIT_AS, &limit) == 0);
  handled = 0;
  std::set_new_handler ([] { handled++; free (reserve); reserve = nullptr; std::set_new_handler (nullptr); });
  p = ::operator new (32 << 20);
  CHECK (handled == 1); ::operator delete (p);
  CHECK (setrlimit (RLIMIT_AS, &old) == 0);
}

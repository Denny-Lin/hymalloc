/* The libraries for tst-cxx-dlopen.c.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include <exception>
#include <new>
static int handled;
extern "C" int run (size_t n)
{
  // No std::string or the like: if the C++ library is a part of this one, it has
  // then only the functions that operator new needs.
  char *volatile s = new char[8000]; delete[] s;
  char *volatile q = (char *) ::operator new[] (n, std::nothrow);
  if (q == nullptr && n < 1000) return 2;
  delete[] q;
  // Each has to call the handler that was set here.
  std::align_val_t v { 64 };
  int failed = 0;
  auto handler = [] { handled++; std::set_new_handler (nullptr); };
#define TRY(get, put) \
  handled = 0; std::set_new_handler (handler); \
  try { void *volatile p = get; if (p == nullptr) throw std::bad_alloc (); put; } \
  catch (const std::bad_alloc &) { if (handled != 1) return 3; failed++; }
  TRY (::operator new (n), ::operator delete (p));
  TRY (::operator new[] (n), ::operator delete[] (p));
  TRY (::operator new (n, v), ::operator delete (p, v));
  TRY (::operator new[] (n, v), ::operator delete[] (p, v));
  TRY (::operator new (n, std::nothrow), ::operator delete (p));
  TRY (::operator new[] (n, std::nothrow), ::operator delete[] (p));
  TRY (::operator new (n, v, std::nothrow), ::operator delete (p, v));
  TRY (::operator new[] (n, v, std::nothrow), ::operator delete[] (p, v));
  std::set_new_handler (nullptr);
  if (failed != 0) return failed == 8 && std::uncaught_exceptions () == 0 ? 42 : 4;
  return std::uncaught_exceptions () == 0 ? 7 : 1;
}

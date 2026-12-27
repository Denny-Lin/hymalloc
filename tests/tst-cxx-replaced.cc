/* A program with its own operators: the others have to call them.
   Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later  */

#include <cstdio>
#include <cstdlib>
#include <new>
#include <unistd.h>
#define CHECK(x) do { if (!(x)) { fprintf (stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); exit (1); } } while (0)
static char room[1 << 20]; static size_t used; static int news, deletes, anews, adeletes;
static void *take (size_t n, size_t a) { used = (used + a - 1) & -a; void *p = room + used; used += n; return p; }
static bool mine (void *p) { return p >= room && p < room + sizeof room; }
// Such a program still sees its environment, and so does malloc: run it again
// with a setting.
static void again (int argc, char **argv)
{
  CHECK (getenv ("LD_PRELOAD") != nullptr);
  if (argc == 1)
    {
      char set[300]; const char *old = getenv ("GLIBC_TUNABLES");
      snprintf (set, sizeof set, "%s%sglibc.malloc.perturb=165", old ? old : "", old && *old ? ":" : "");
      setenv ("GLIBC_TUNABLES", set, 1);
      execl ("/proc/self/exe", argv[0], "again", (char *) nullptr);
      exit (1);
    }
  unsigned char *volatile p = (unsigned char *) malloc (5000);
  CHECK (p != nullptr && p[100] == (165 ^ 255));
  free (p);
}
#ifndef ARRAYS
void *operator new (size_t n) { news++; return take (n, 16); }
void operator delete (void *p) noexcept { deletes++; CHECK (p == nullptr || mine (p)); }
#endif
#ifdef ARRAYS
static int arrays, darrays, aarrays, adarrays;
void *operator new[] (size_t n) { arrays++; return take (n, 16); }
void operator delete[] (void *p) noexcept { darrays++; CHECK (mine (p)); }
void *operator new[] (size_t n, std::align_val_t a) { aarrays++; return take (n, (size_t) a); }
void operator delete[] (void *p, std::align_val_t) noexcept { adarrays++; CHECK (mine (p)); }
int main (int argc, char **argv)
{
  again (argc, argv);
  void *p; std::align_val_t v { 64 };
#define PAIR(get, put) p = get; CHECK (mine (p)); put
  PAIR (::operator new[] (10), ::operator delete[] (p, 10ul));
  PAIR (::operator new[] (10, std::nothrow), ::operator delete[] (p, std::nothrow));
  CHECK (arrays == 2 && darrays == 2);
  PAIR (::operator new[] (10, v), ::operator delete[] (p, 10ul, v));
  PAIR (::operator new[] (10, v, std::nothrow), ::operator delete[] (p, v, std::nothrow));
  CHECK (aarrays == 2 && adarrays == 2);
  p = ::operator new (10); CHECK (!mine (p)); ::operator delete (p, 10ul);
  p = ::operator new (10, std::nothrow); CHECK (!mine (p)); ::operator delete (p);
}
#else
#ifdef ALIGNED
void *operator new (size_t n, std::align_val_t a) { anews++; return take (n, (size_t) a); }
void operator delete (void *p, std::align_val_t) noexcept { adeletes++; CHECK (mine (p)); }
#endif
int main (int argc, char **argv)
{
  again (argc, argv);
  void *p;
#define PAIR(get, put) p = get; CHECK (mine (p)); put
  PAIR (::operator new (10), ::operator delete (p, 10ul));
  PAIR (::operator new[] (10), ::operator delete[] (p));
  PAIR (::operator new[] (10), ::operator delete[] (p, 10ul));
  PAIR (::operator new (10, std::nothrow), ::operator delete (p, std::nothrow));
  PAIR (::operator new[] (10, std::nothrow), ::operator delete[] (p, std::nothrow));
  CHECK (news == 5 && deletes == 5);
  std::align_val_t v { 64 };
#ifdef ALIGNED
  PAIR (::operator new (10, v), ::operator delete (p, 10ul, v));
  PAIR (::operator new[] (10, v), ::operator delete[] (p, v));
  PAIR (::operator new[] (10, v), ::operator delete[] (p, 10ul, v));
  PAIR (::operator new (10, v, std::nothrow), ::operator delete (p, v, std::nothrow));
  PAIR (::operator new[] (10, v, std::nothrow), ::operator delete[] (p, v, std::nothrow));
  CHECK (anews == 5 && adeletes == 5);
#else
  p = ::operator new[] (10, v); CHECK (!mine (p)); ::operator delete[] (p, v);
#endif
}
#endif

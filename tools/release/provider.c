/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <gnu/libc-version.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

int
main (int argc, char **argv)
{
  static const char *const names[] = {
    "malloc", "free", "calloc", "realloc", "posix_memalign", "aligned_alloc",
    "malloc_usable_size", "malloc_trim", "mallopt", "malloc_info"
  };
  if (argc != 2) return 2;
  struct stat expected;
  if (stat (argv[1], &expected) != 0) return 1;
  for (size_t i = 0; i < sizeof names / sizeof names[0]; i++)
    {
      Dl_info info;
      struct stat actual;
      void *symbol = dlsym (RTLD_DEFAULT, names[i]);
      if (symbol == NULL || dladdr (symbol, &info) == 0
          || info.dli_fname == NULL || stat (info.dli_fname, &actual) != 0
          || actual.st_dev != expected.st_dev || actual.st_ino != expected.st_ino)
        {
          fprintf (stderr, "wrong provider: %s\n", names[i]);
          return 1;
        }
    }
  unsigned char *p = malloc (123);
  if (p == NULL) return 1;
  memset (p, 0x5a, 123);
  unsigned char *q = realloc (p, 100000);
  if (q == NULL) { free (p); return 1; }
  for (size_t i = 0; i < 123; i++) if (q[i] != 0x5a) return 1;
  free (q);
  p = calloc (31, 37);
  if (p == NULL) return 1;
  for (size_t i = 0; i < 31 * 37; i++) if (p[i] != 0) return 1;
  free (p);
  void *aligned;
  if (posix_memalign (&aligned, 4096, 8192) != 0
      || (uintptr_t) aligned % 4096 != 0) return 1;
  memset (aligned, 0x5a, 8192);
  free (aligned);
  aligned = aligned_alloc (64, 128);
  if (aligned == NULL || (uintptr_t) aligned % 64 != 0) return 1;
  free (aligned);
  printf ("provider and content passed; host glibc %s\n", gnu_get_libc_version ());
  return 0;
}

/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   The budget is 1% when glibc.malloc.trim_overhead is not set, and a
   value that is set, 0 included, replaces it.  The banner that
   HYMALLOC_VERBOSE prints when malloc is set up gives the budget.  */

#include "test.h"
#include <sys/wait.h>

/* Run this program again with GLIBC_TUNABLES set to TUNABLES, or unset
   if it is NULL, and check that the banner gives BUDGET.  */
static void
check_budget (char *self, const char *tunables, const char *budget)
{
  int fd[2];
  CHECK (pipe (fd) == 0);
  pid_t pid = fork ();
  CHECK (pid >= 0);
  if (pid == 0)
    {
      dup2 (fd[1], STDERR_FILENO);
      close (fd[0]);
      close (fd[1]);
      if (tunables != NULL)
	setenv ("GLIBC_TUNABLES", tunables, 1);
      else
	unsetenv ("GLIBC_TUNABLES");
      setenv ("HYMALLOC_VERBOSE", "1", 1);
      setenv ("HYMALLOC_TEST_CHILD", "1", 1);
      execl ("/proc/self/exe", self, (char *) NULL);
      _exit (127);
    }
  close (fd[1]);
  char out[512];
  size_t n = 0;
  ssize_t r;
  while (n < sizeof out - 1 && (r = read (fd[0], out + n, sizeof out - 1 - n)) > 0)
    n += r;
  out[n] = '\0';
  close (fd[0]);
  int status;
  CHECK (waitpid (pid, &status, 0) == pid);
  CHECK (WIFEXITED (status) && WEXITSTATUS (status) == 0);
  char want[64];
  snprintf (want, sizeof want, "release budget %s\n", budget);
  if (strstr (out, want) == NULL)
    FAIL ("with GLIBC_TUNABLES=%s, expected \"%s\" in: %s",
	  tunables != NULL ? tunables : "(unset)", budget, out);
}

int
main (int argc, char **argv)
{
  (void) argc;
  if (getenv ("HYMALLOC_TEST_CHILD") != NULL)
    {
      free (malloc (1));
      return 0;
    }
  check_hymalloc ();
  check_budget (argv[0], NULL, "1.0%");
  check_budget (argv[0], "glibc.malloc.top_pad=0", "1.0%");
  check_budget (argv[0], "glibc.malloc.trim_overhead=0", "0.0%");
  check_budget (argv[0], "glibc.malloc.trim_overhead=50", "5.0%");
  return 0;
}

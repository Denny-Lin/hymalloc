# Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
# SPDX-License-Identifier: LGPL-2.1-or-later
"""Write a diagnostic copy of calls.c; run generation and compilation on GitHub.

Only the allocation timer gains an intermediate clock. Event collection is
outside malloc/free timed regions. Event-tail counts include the entire occupied
quantile bin, so ties can include more than the nominal top percentile.
"""
import argparse
from pathlib import Path


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise ValueError("expected exactly one source match: " + old[:100])
    return source.replace(old, new, 1)


def generate(source):
    source = replace_once(source, "#include <pthread.h>",
                          "/* Generated diagnostic: added clocks and event recording perturb timing. */\n"
                          "#include <stdint.h>\n#include <inttypes.h>\n#include <pthread.h>")
    source = replace_once(source, "  long count;\n};", "  long count;\n  uint64_t total_ns;\n};")
    source = replace_once(source, "struct worker\n{", r'''enum { DIAGNOSTIC_EVENT_BITS = 32 };
extern unsigned long hymalloc_diagnostic_take_events (void)
  __attribute__ ((weak));

struct diagnostic_event
{
  uint64_t malloc_calls, free_calls;
  unsigned malloc_bins[BINS], free_bins[BINS];
};

struct worker
{''')
    source = replace_once(source, "  struct calls m, f;", r'''  struct calls m, f;
  struct calls alloc_only, write_only;
  unsigned long malloc_mask, free_mask;
  struct diagnostic_event events[DIAGNOSTIC_EVENT_BITS];''')
    source = replace_once(source, "static struct worker w[MAX_THREADS];", r'''static struct worker w[MAX_THREADS];
static __thread struct worker *diagnostic_worker;''')
    source = replace_once(source, "  c->count++;", "  c->count++;\n  c->total_ns += (uint64_t) ns;")
    source = replace_once(source, "static inline size_t\nsize (struct worker *me)", r'''static unsigned long
diagnostic_events (void)
{
  unsigned long mask = hymalloc_diagnostic_take_events == NULL
    ? 0 : hymalloc_diagnostic_take_events ();
  if ((mask & ~0xffffffffUL) != 0)
    abort ();
  return mask;
}

static void
diagnostic_note_events (struct worker *me, int allocation, long ns,
                        unsigned long mask)
{
  if (allocation)
    me->malloc_mask |= mask;
  else
    me->free_mask |= mask;
  while (mask != 0)
    {
      unsigned bit = __builtin_ctzl (mask);
      struct diagnostic_event *event = &me->events[bit];
      if (allocation)
        {
          event->malloc_calls++;
          event->malloc_bins[bin_of (ns)]++;
        }
      else
        {
          event->free_calls++;
          event->free_bins[bin_of (ns)]++;
        }
      mask &= mask - 1;
    }
}

static inline size_t
size (struct worker *me)''')
    source = replace_once(source, "  char *p = malloc (n);\n  if (p == NULL)", r'''  char *p = malloc (n);
  __asm__ __volatile__ ("" : "+r" (p) : : "memory");
  long allocated = now ();
  if (p == NULL)''')
    source = replace_once(source, "  note (c, now () - t);\n  return p;", r'''  __asm__ __volatile__ ("" : : "r" (p) : "memory");
  long end = now ();
  unsigned long events = diagnostic_events ();
  note (c, end - t);
  if (c == &me->m)
    {
      note (&me->alloc_only, allocated - t);
      note (&me->write_only, end - allocated);
      diagnostic_note_events (me, 1, end - t, events);
    }
  return p;''')
    source = replace_once(source, "  free (p);\n  note (c, now () - t);", r'''  free (p);
  long end = now ();
  unsigned long events = diagnostic_events ();
  note (c, end - t);
  struct worker *me = diagnostic_worker;
  if (c == &me->f)
    diagnostic_note_events (me, 0, end - t, events);''')
    source = replace_once(source, "  struct worker *me = arg;", "  struct worker *me = arg;\n  diagnostic_worker = me;")
    source = replace_once(source, "/* The step of the clock.", r'''/* Same nearest-rank lower-bound bins as the original malloc/free histograms. */
static double
diagnostic_quantile (int writes, long one_in)
{
  long all = 0, seen = 0;
  for (int i = 0; i < threads; i++)
    all += (writes ? &w[i].write_only : &w[i].alloc_only)->count;
  for (int b = 0; b < BINS; b++)
    {
      long n = 0;
      for (int i = 0; i < threads; i++)
        n += (writes ? &w[i].write_only : &w[i].alloc_only)->bin[b];
      if (n == 0)
        continue;
      if (n >= all - all / one_in - seen)
        return bin_value (b);
      seen += n;
    }
  return -1;
}

static void
diagnostic_print (void)
{
  uint64_t allocation_ns = 0, writes_ns = 0, malloc_ns = 0, free_ns = 0;
  long allocations = 0, frees = 0;
  unsigned long malloc_mask = 0, free_mask = 0;
  for (int i = 0; i < threads; i++)
    {
      struct worker *me = &w[i];
      if (me->alloc_only.count != me->m.count
          || me->write_only.count != me->m.count
          || me->alloc_only.total_ns + me->write_only.total_ns != me->m.total_ns)
        abort ();
      allocations += me->m.count;
      frees += me->f.count;
      allocation_ns += me->alloc_only.total_ns;
      writes_ns += me->write_only.total_ns;
      malloc_ns += me->m.total_ns;
      free_ns += me->f.total_ns;
      malloc_mask |= me->malloc_mask;
      free_mask |= me->free_mask;
    }
  double m_q[3] = {quantile (0, 100), quantile (0, 1000), quantile (0, 10000)};
  double f_q[3] = {quantile (1, 100), quantile (1, 1000), quantile (1, 10000)};
  uint64_t malloc_tail_total[3] = {0}, free_tail_total[3] = {0};
  for (int i = 0; i < threads; i++)
    for (int b = 0; b < BINS; b++)
      for (unsigned q = 0; q < 3; q++)
        {
          if (m_q[q] >= 0 && bin_value (b) >= m_q[q])
            malloc_tail_total[q] += w[i].m.bin[b];
          if (f_q[q] >= 0 && bin_value (b) >= f_q[q])
            free_tail_total[q] += w[i].f.bin[b];
        }
  printf (",\"diagnostic\":true,\"alloc_only_count\":%ld,\"write_only_count\":%ld,"
          "\"alloc_only_ns\":[%.0f,%.0f,%.0f],\"write_only_ns\":[%.0f,%.0f,%.0f],"
          "\"phase_ns\":{\"allocation\":%" PRIu64 ",\"writes\":%" PRIu64
          ",\"malloc_and_writes\":%" PRIu64 ",\"free\":%" PRIu64 "},"
          "\"event_getter\":%s,\"malloc_event_mask\":%lu,\"free_event_mask\":%lu,"
          "\"malloc_tail_total_calls\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 "],"
          "\"free_tail_total_calls\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 "],"
          "\"event_tail_rule\":\"at_or_above_occupied_quantile_bin\",\"events\":[",
          allocations, allocations,
          diagnostic_quantile (0, 100), diagnostic_quantile (0, 1000), diagnostic_quantile (0, 10000),
          diagnostic_quantile (1, 100), diagnostic_quantile (1, 1000), diagnostic_quantile (1, 10000),
          allocation_ns, writes_ns, malloc_ns, free_ns,
          hymalloc_diagnostic_take_events == NULL ? "false" : "true",
          malloc_mask, free_mask,
          malloc_tail_total[0], malloc_tail_total[1], malloc_tail_total[2],
          free_tail_total[0], free_tail_total[1], free_tail_total[2]);
  for (unsigned bit = 0; bit < DIAGNOSTIC_EVENT_BITS; bit++)
    {
      uint64_t malloc_calls = 0, free_calls = 0;
      uint64_t malloc_histogram = 0, free_histogram = 0;
      uint64_t malloc_tail[3] = {0}, free_tail[3] = {0};
      for (int i = 0; i < threads; i++)
        {
          const struct diagnostic_event *e = &w[i].events[bit];
          malloc_calls += e->malloc_calls;
          free_calls += e->free_calls;
          for (int b = 0; b < BINS; b++)
            {
              malloc_histogram += e->malloc_bins[b];
              free_histogram += e->free_bins[b];
              for (unsigned q = 0; q < 3; q++)
                {
                  if (m_q[q] >= 0 && bin_value (b) >= m_q[q])
                    malloc_tail[q] += e->malloc_bins[b];
                  if (f_q[q] >= 0 && bin_value (b) >= f_q[q])
                    free_tail[q] += e->free_bins[b];
                }
            }
        }
      if (malloc_calls != malloc_histogram || free_calls != free_histogram
          || malloc_calls > (uint64_t) allocations || free_calls > (uint64_t) frees)
        abort ();
      printf ("%s{\"bit\":%u,\"malloc_calls\":%" PRIu64 ",\"free_calls\":%" PRIu64
              ",\"malloc_tail_calls\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64
              "],\"free_tail_calls\":[%" PRIu64 ",%" PRIu64 ",%" PRIu64 "]}",
              bit == 0 ? "" : ",", bit, malloc_calls, free_calls,
              malloc_tail[0], malloc_tail[1], malloc_tail[2],
              free_tail[0], free_tail[1], free_tail[2]);
    }
  printf ("]");
}

/* The step of the clock.''')
    source = replace_once(source, r'''      printf ("%.0f,%.0f,%.0f],\"free_ns\":[%.0f,%.0f,%.0f]}\n",
              quantile (0, 100), quantile (0, 1000), quantile (0, 10000),
              quantile (1, 100), quantile (1, 1000), quantile (1, 10000));''', r'''      printf ("%.0f,%.0f,%.0f],\"free_ns\":[%.0f,%.0f,%.0f]",
              quantile (0, 100), quantile (0, 1000), quantile (0, 10000),
              quantile (1, 100), quantile (1, 1000), quantile (1, 10000));
      diagnostic_print ();
      printf ("}\n");''')
    return source


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument("--source", type=Path, default=Path("bench/programs/calls.c"))
    args = parser.parse_args()
    if args.output.resolve() == args.source.resolve():
        parser.error("diagnostic output must not overwrite the original source")
    transformed = generate(args.source.read_text())
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(transformed)


if __name__ == "__main__":
    main()

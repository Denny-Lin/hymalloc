/* Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
   SPDX-License-Identifier: LGPL-2.1-or-later

   Mechanistic split of the pinned malloc-large workload. Resource snapshots,
   phase clocks and event recording perturb it: these are diagnostic timings,
   not replacements for the unmodified benchmark's performance results. */
#ifndef _GNU_SOURCE
# define _GNU_SOURCE 1
#endif
#include <charconv>
#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <random>
#include <sys/resource.h>
#include <time.h>

extern "C" unsigned long hymalloc_diagnostic_take_events (void)
  __attribute__ ((weak));

namespace {
constexpr unsigned steps = 64, bins = steps * 36, event_bits = 32;

[[noreturn]] void fail (const char *message)
{
  std::fprintf (stderr, "split-large: %s\n", message);
  std::exit (1);
}

uint64_t now ()
{
  timespec t;
  if (clock_gettime (CLOCK_MONOTONIC, &t) != 0)
    fail ("clock_gettime failed");
  return uint64_t (t.tv_sec) * 1000000000 + uint64_t (t.tv_nsec);
}

long faults ()
{
  rusage usage {};
  if (getrusage (RUSAGE_THREAD, &usage) != 0)
    fail ("getrusage failed");
  return usage.ru_minflt;
}

unsigned long take_events ()
{
  unsigned long mask = hymalloc_diagnostic_take_events == nullptr
    ? 0 : hymalloc_diagnostic_take_events ();
  if ((mask & ~0xffffffffUL) != 0)
    fail ("unknown event bit above 31");
  return mask;
}

unsigned bin_of (uint64_t ns)
{
  if (ns < steps)
    return unsigned (ns);
  unsigned shift = 63 - __builtin_clzll (ns) - 6;
  unsigned b = (shift + 1) * steps + unsigned (ns >> shift) - steps;
  return b < bins ? b : bins - 1;
}

uint64_t bin_value (unsigned b)
{
  return b < steps ? b
    : uint64_t (b % steps + steps) << (b / steps - 1);
}

struct phase {
  uint64_t count = 0, ns = 0, minor_faults = 0, mask = 0;
  uint64_t histogram[bins] {}, events[event_bits] {};

  void record (uint64_t elapsed, long before, long after,
               unsigned long observed)
  {
    if (after < before)
      fail ("minor-fault counter moved backwards");
    ++count;
    ns += elapsed;
    minor_faults += uint64_t (after - before);
    ++histogram[bin_of (elapsed)];
    mask |= observed;
    while (observed != 0)
      {
        unsigned bit = __builtin_ctzl (observed);
        ++events[bit];
        observed &= observed - 1;
      }
  }

  void quantile (uint64_t one_in, uint64_t minimum) const
  {
    if (count < minimum)
      {
        std::printf ("null");
        return;
      }
    uint64_t need = count - count / one_in, seen = 0;
    for (unsigned b = 0; b < bins; ++b)
      if ((seen += histogram[b]) >= need)
        {
          std::printf ("%" PRIu64, bin_value (b));
          return;
        }
    fail ("incomplete histogram");
  }

  void print (const char *name) const
  {
    std::printf ("\"%s\":{\"count\":%" PRIu64 ",\"total_ns\":%" PRIu64
                 ",\"minor_faults\":%" PRIu64 ",\"quantiles_ns\":[",
                 name, count, ns, minor_faults);
    quantile (100, 1000);
    std::printf (",");
    quantile (1000, 10000);
    std::printf (",");
    quantile (10000, 100000);
    std::printf ("],\"event_mask\":%" PRIu64 ",\"event_calls\":[", mask);
    for (unsigned b = 0; b < event_bits; ++b)
      std::printf ("%s%" PRIu64, b == 0 ? "" : ",", events[b]);
    std::printf ("]}");
  }
};

uint32_t argument (const char *text)
{
  uint32_t value;
  auto result = std::from_chars (text, text + std::strlen (text), value);
  if (result.ec != std::errc () || *result.ptr != '\0')
    fail ("arguments must be unsigned 32-bit decimal integers");
  return value;
}
} // namespace

int main (int argc, char **argv)
{
  if (argc > 3)
    fail ("usage: split-large [SEED [ITERATIONS]]");
  uint32_t seed = argc > 1 ? argument (argv[1]) : 42;
  uint32_t iterations = argc > 2 ? argument (argv[2]) : 2000;
  if (iterations == 0)
    fail ("iterations must be positive");

  constexpr unsigned live = 20;
  std::unique_ptr<char[]> buffers[live];
  std::mt19937 gen (seed);
  std::uniform_int_distribution<> sizes (5 * 1024 * 1024, 25 * 1024 * 1024);
  std::uniform_int_distribution<> slots (0, live - 1);
  phase allocation, writes, old_free;
  uint64_t bytes = 0, free_count = 0, checksum = 1469598103934665603ULL;

  /* Empty-region and resource-call calibration are outside the workload.
     The resource-call value includes the surrounding clock measurement. */
  constexpr unsigned calibration_samples = 1024;
  uint64_t clock_ns = 0, resource_ns = 0;
  for (unsigned i = 0; i < calibration_samples; ++i)
    {
      uint64_t begin = now ();
      clock_ns += now () - begin;
      begin = now ();
      (void) faults ();
      resource_ns += now () - begin;
    }
  (void) take_events ();
  uint64_t loop_begin = now ();
  try
    {
      for (uint32_t i = 0; i < iterations; ++i)
        {
          /* Match the upstream distribution-call order exactly. */
          unsigned index = unsigned (slots (gen));
          size_t n = size_t (sizes (gen));
          long before = faults ();
          uint64_t begin = now ();
          char *p = new char[n];
          /* Escape the pointer before zeroing: prevent new[] plus memset
             from becoming calloc or being removed as dead allocation. */
          __asm__ __volatile__ ("" : "+r" (p) : : "memory");
          uint64_t end = now ();
          long after = faults ();
          allocation.record (end - begin, before, after, take_events ());

          before = faults ();
          begin = now ();
          std::memset (p, 0, n);
          __asm__ __volatile__ ("" : : "r" (p) : "memory");
          end = now ();
          after = faults ();
          writes.record (end - begin, before, after, take_events ());
          if (*(volatile unsigned char *) p != 0
              || *(volatile unsigned char *) (p + n - 1) != 0)
            fail ("zeroing did not reach both ends");
          bytes += n;
          checksum = (checksum ^ (uint64_t (n) + index)) * 1099511628211ULL;

          bool had_old = buffers[index] != nullptr;
          before = faults ();
          begin = now ();
          buffers[index].reset (p);
          __asm__ __volatile__ ("" : : : "memory");
          end = now ();
          after = faults ();
          old_free.record (end - begin, before, after, take_events ());
          free_count += had_old;
        }
    }
  catch (const std::bad_alloc &)
    {
      fail ("new[] failed");
    }
  uint64_t loop_ns = now () - loop_begin;
  uint64_t phase_ns = allocation.ns + writes.ns + old_free.ns;
  if (phase_ns > loop_ns || allocation.count != iterations
      || writes.count != iterations || old_free.count != iterations)
    fail ("phase accounting mismatch");
  /* As in the original, destruction of the final live buffers is outside
     the measured loop. It is still included by a whole-process launcher. */
  for (auto &buffer : buffers)
    buffer.reset ();

  std::printf ("{\"kind\":\"split-large\",\"diagnostic\":true,\"seed\":%" PRIu32
               ",\"iterations\":%" PRIu32 ",\"bytes_written\":%" PRIu64
               ",\"allocation_count\":%" PRIu64 ",\"free_count\":%" PRIu64
               ",\"total_ns\":%" PRIu64 ",\"phase_ns\":%" PRIu64
               ",\"unmeasured_loop_ns\":%" PRIu64 ",\"checksum\":%" PRIu64
               ",\"event_getter\":%s,\"phase_faults_include_clock_boundaries\":true,"
               "\"old_free_quantiles_include_null_resets\":true,"
               "\"quantile_order\":[\"p99\",\"p99.9\",\"p99.99\"],"
               "\"quantiles_are_histogram_lower_bounds\":true,"
               "\"calibration_samples\":%u,\"empty_timed_region_mean_ns\":%.3f,"
               "\"getrusage_with_clocks_mean_ns\":%.3f,\"phases\":{",
               seed, iterations, bytes, allocation.count, free_count, loop_ns,
               phase_ns, loop_ns - phase_ns, checksum,
               hymalloc_diagnostic_take_events != nullptr ? "true" : "false",
               calibration_samples, double (clock_ns) / calibration_samples,
               double (resource_ns) / calibration_samples);
  allocation.print ("allocation");
  std::printf (",");
  writes.print ("writes");
  std::printf (",");
  old_free.print ("old_free");
  std::printf ("}}\n");
  return 0;
}

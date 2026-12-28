// Copyright (C) 2026 Hungyu Lin <dennylin0707@gmail.com>
// SPDX-License-Identifier: LGPL-2.1-or-later

#include <stdint.h>

#include "absl/time/time.h"
#include "tcmalloc/malloc_extension.h"

// Called by the benchmark after main starts. These getters report the actual
// allocator settings; they do not change the release rate or skip intervals.
extern "C" int bench_google_per_cpu_active(void) {
  return tcmalloc::MallocExtension::PerCpuCachesActive();
}

extern "C" int bench_google_needs_background(void) {
  return tcmalloc::MallocExtension::NeedsProcessBackgroundActions();
}

extern "C" uint64_t bench_google_release_rate(void) {
  return static_cast<uint64_t>(
      tcmalloc::MallocExtension::GetBackgroundReleaseRate());
}

extern "C" int64_t bench_google_short_ns(void) {
  return absl::ToInt64Nanoseconds(
      tcmalloc::MallocExtension::GetSkipSubreleaseShortInterval());
}

extern "C" int64_t bench_google_long_ns(void) {
  return absl::ToInt64Nanoseconds(
      tcmalloc::MallocExtension::GetSkipSubreleaseLongInterval());
}

// The benchmark may call this in a thread that it starts after main. There is
// no constructor or thread startup here, and both modes use the same library.
extern "C" void bench_google_background(void) {
  tcmalloc::MallocExtension::ProcessBackgroundActions();
}

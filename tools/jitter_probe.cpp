// Usage: jitter_probe [seconds=5]
// Spins reading the TSC and counts large gaps between consecutive reads.
// Run it pinned (taskset) to see how noisy a core is, independent of Tickline code.

#include <x86intrin.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <iostream>

namespace {

using Clock = std::chrono::steady_clock;

double tsc_ghz() {
  const auto t0 = Clock::now();
  const std::uint64_t c0 = __rdtsc();
  while (Clock::now() - t0 < std::chrono::milliseconds(200)) {
  }
  const std::uint64_t c1 = __rdtsc();
  const auto t1 = Clock::now();
  return static_cast<double>(c1 - c0) / std::chrono::duration<double, std::nano>(t1 - t0).count();
}

}  // namespace

int main(int argc, char** argv) {
  const double secs = argc > 1 ? std::atof(argv[1]) : 5.0;
  const double ghz = tsc_ghz();
  const double ticks_per_us = ghz * 1000.0;
  const auto unit = static_cast<std::uint64_t>(ticks_per_us);

  const std::uint64_t thresholds[4] = {unit * 10, unit * 100, unit * 1000, unit * 10000};
  std::uint64_t counts[4] = {0, 0, 0, 0};
  std::uint64_t worst = 0;

  const std::uint64_t start = __rdtsc();
  const std::uint64_t end = start + static_cast<std::uint64_t>(secs * ghz * 1e9);
  std::uint64_t prev = start;
  std::uint64_t now = start;
  while (now < end) {
    now = __rdtsc();
    const std::uint64_t gap = now - prev;
    prev = now;
    if (gap > worst) worst = gap;
    for (std::size_t i = 0; i < 4; ++i) {
      if (gap > thresholds[i]) ++counts[i];
    }
  }

  std::cout << std::fixed << std::setprecision(3) << "TSC " << ghz << " GHz, ran " << secs
            << " s\n"
            << std::setprecision(1) << "gaps > 10 us  : " << counts[0] << "\n"
            << "gaps > 100 us : " << counts[1] << "\n"
            << "gaps > 1 ms   : " << counts[2] << "\n"
            << "gaps > 10 ms  : " << counts[3] << "\n"
            << "worst gap     : " << static_cast<double>(worst) / ticks_per_us << " us\n";
  return 0;
}
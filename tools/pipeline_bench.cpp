// Usage: pipeline_bench <itch-file> <SYMBOL> [rate_events_per_sec=1000000] [queue_capacity=65536] [runs=3]
// Producer thread -> SPSC queue -> consumer thread applying events to the book.
// rate 0 skips the paced latency run.

#include <x86intrin.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "tickline/event.hpp"
#include "tickline/itch.hpp"
#include "tickline/mapped_file.hpp"
#include "tickline/order_book.hpp"
#include "tickline/spsc_queue.hpp"

using namespace tickline;

namespace {

using Clock = std::chrono::steady_clock;

struct Msg {
  Event ev;
  std::uint64_t t;  // scheduled (paced) push time in TSC ticks
};

class Finder : public itch::NullHandler {
 public:
  explicit Finder(std::string symbol) : symbol_(std::move(symbol)) {}
  void on_directory(const itch::StockDirectory& m) {
    if (itch::trim_symbol(m.symbol) == symbol_) {
      locate_ = m.locate;
      found_ = true;
    }
  }
  bool found() const noexcept { return found_; }
  std::uint16_t locate() const noexcept { return locate_; }

 private:
  std::string symbol_;
  std::uint16_t locate_ = 0;
  bool found_ = false;
};

double tsc_ghz() {
  const auto t0 = Clock::now();
  const std::uint64_t c0 = __rdtsc();
  while (Clock::now() - t0 < std::chrono::milliseconds(200)) {
  }
  const std::uint64_t c1 = __rdtsc();
  const auto t1 = Clock::now();
  return static_cast<double>(c1 - c0) / std::chrono::duration<double, std::nano>(t1 - t0).count();
}

double percentile_ns(const std::vector<std::uint32_t>& sorted, double p, double ghz) {
  const auto idx = static_cast<std::size_t>(p * static_cast<double>(sorted.size() - 1));
  return static_cast<double>(sorted[idx]) / ghz;
}

struct RunResult {
  double secs = 0;
  std::uint64_t rejected = 0;
  std::size_t final_orders = 0;
  std::vector<std::uint32_t> lat;
};

// paced: producer releases event i at start + i * ticks_per_event (no catching up),
// and latency = pop time - scheduled time, so a slow consumer cannot hide its delay.
RunResult run_pipeline(const std::vector<Event>& events, std::size_t peak, std::size_t cap,
                       double ticks_per_event, bool paced) {
  SpscQueue<Msg> q(cap);
  OrderBook book(peak);
  RunResult res;
  const std::size_t n = events.size();
  if (paced) res.lat.assign(n, 0);

  std::atomic<bool> go{false};
  std::uint64_t t_start = 0;
  Clock::time_point wall0;
  Clock::time_point wall1;

  std::thread producer([&] {
    while (!go.load(std::memory_order_acquire)) _mm_pause();
    for (std::size_t i = 0; i < n; ++i) {
      Msg m{events[i], 0};
      if (paced) {
        m.t = t_start + static_cast<std::uint64_t>(static_cast<double>(i) * ticks_per_event);
        while (__rdtsc() < m.t) _mm_pause();
      }
      while (!q.try_push(m)) _mm_pause();
    }
  });

  std::thread consumer([&] {
    while (!go.load(std::memory_order_acquire)) _mm_pause();
    Msg m{};
    for (std::size_t i = 0; i < n; ++i) {
      while (!q.try_pop(m)) _mm_pause();
      if (paced) {
        const std::uint64_t now = __rdtsc();
        const std::uint64_t d = now > m.t ? now - m.t : 0;
        res.lat[i] = static_cast<std::uint32_t>(
            std::min<std::uint64_t>(d, std::numeric_limits<std::uint32_t>::max()));
      }
      if (!apply_event(book, m.ev)) ++res.rejected;
    }
    wall1 = Clock::now();
  });

  wall0 = Clock::now();
  t_start = __rdtsc() + 2'000'000;
  go.store(true, std::memory_order_release);
  producer.join();
  consumer.join();

  res.secs = std::chrono::duration<double>(wall1 - wall0).count();
  res.final_orders = book.order_count();
  return res;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "usage: pipeline_bench <itch-file> <SYMBOL> [rate] [queue_capacity] [runs]\n";
    return 2;
  }
  const double rate = argc > 3 ? std::atof(argv[3]) : 1e6;
  const std::size_t cap =
      argc > 4 ? static_cast<std::size_t>(std::strtoull(argv[4], nullptr, 10)) : 65536;
  const int runs = argc > 5 ? std::max(1, std::atoi(argv[5])) : 3;

  try {
    if (std::thread::hardware_concurrency() < 2) {
      std::cerr << "warning: fewer than 2 hardware threads; results will be meaningless\n";
    }

    MappedFile file(argv[1]);
    Finder finder(argv[2]);
    itch::parse_stream(file.data(), file.size(), finder);
    if (!finder.found()) {
      std::cerr << "symbol not found: " << argv[2] << "\n";
      return 1;
    }
    std::vector<Event> events;
    EventRecorder rec(finder.locate(), events);
    itch::parse_stream(file.data(), file.size(), rec);

    // Reference single-thread pass: expected result and peak size.
    std::size_t peak = 0;
    std::size_t base_final = 0;
    std::uint64_t base_rejected = 0;
    {
      OrderBook book;
      for (const Event& e : events) {
        if (!apply_event(book, e)) ++base_rejected;
        peak = std::max(peak, book.order_count());
      }
      base_final = book.order_count();
    }

    const auto n = static_cast<double>(events.size());
    std::cout << argv[2] << ": " << events.size() << " events, queue capacity " << cap
              << ", peak open orders " << peak << "\n\n";

    std::vector<double> single;
    for (int r = 0; r < runs; ++r) {
      OrderBook book(peak);
      const auto t0 = Clock::now();
      for (const Event& e : events) apply_event(book, e);
      const auto t1 = Clock::now();
      single.push_back(std::chrono::duration<double>(t1 - t0).count());
    }
    std::sort(single.begin(), single.end());

    std::vector<double> piped;
    bool consistent = true;
    for (int r = 0; r < runs; ++r) {
      const RunResult res = run_pipeline(events, peak, cap, 0.0, false);
      piped.push_back(res.secs);
      consistent = consistent && res.rejected == base_rejected && res.final_orders == base_final;
    }
    std::sort(piped.begin(), piped.end());

    std::cout << std::fixed << std::setprecision(2)
              << "single thread (book only)      : " << n / single[single.size() / 2] / 1e6
              << " M events/s (median of " << runs << ")\n"
              << "two threads (queue + book)     : " << n / piped[piped.size() / 2] / 1e6
              << " M events/s (median of " << runs << ")\n"
              << "pipeline result matches single : " << (consistent ? "yes" : "NO (BUG)") << "\n";

    if (rate > 0) {
      const double ghz = tsc_ghz();
      RunResult res = run_pipeline(events, peak, cap, ghz * 1e9 / rate, true);
      std::sort(res.lat.begin(), res.lat.end());
      std::cout << "\npaced at " << std::setprecision(0) << rate << " events/s, TSC "
                << std::setprecision(3) << ghz << " GHz"
                << (res.rejected == base_rejected && res.final_orders == base_final
                        ? ""
                        : "  RESULT MISMATCH (BUG)")
                << "\nqueue transit latency (ns, scheduled push -> pop):\n"
                << std::setprecision(1) << "  p50    " << percentile_ns(res.lat, 0.50, ghz) << "\n"
                << "  p90    " << percentile_ns(res.lat, 0.90, ghz) << "\n"
                << "  p99    " << percentile_ns(res.lat, 0.99, ghz) << "\n"
                << "  p99.9  " << percentile_ns(res.lat, 0.999, ghz) << "\n"
                << "  max    " << percentile_ns(res.lat, 1.0, ghz) << "  (OS jitter, ignore)\n";
    }
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 1;
  }
  return 0;
}
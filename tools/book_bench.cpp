// Usage: book_bench <itch-file> <SYMBOL|busiest> [runs]

#include <x86intrin.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <string>
#include <vector>

#include "tickline/event.hpp"
#include "tickline/itch.hpp"
#include "tickline/mapped_file.hpp"
#include "tickline/order_book.hpp"

using namespace tickline;

namespace {

using Clock = std::chrono::steady_clock;

class SymbolCounter : public itch::NullHandler {
 public:
  SymbolCounter() : counts_(65536, std::uint32_t{0}), names_(65536) {}
  void on_add(const itch::AddOrder& m) { ++counts_[m.locate]; }
  void on_execute(const itch::OrderExecuted& m) { ++counts_[m.locate]; }
  void on_cancel(const itch::OrderCancel& m) { ++counts_[m.locate]; }
  void on_delete(const itch::OrderDelete& m) { ++counts_[m.locate]; }
  void on_replace(const itch::OrderReplace& m) { ++counts_[m.locate]; }
  void on_directory(const itch::StockDirectory& m) {
    names_[m.locate] = std::string(itch::trim_symbol(m.symbol));
  }
  const std::vector<std::uint32_t>& counts() const { return counts_; }
  const std::vector<std::string>& names() const { return names_; }

 private:
  std::vector<std::uint32_t> counts_;
  std::vector<std::string> names_;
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

void print_book(const OrderBook& b, const char* label) {
  std::cout << label << " (orders=" << b.order_count() << ", bid levels=" << b.bid_levels()
            << ", ask levels=" << b.ask_levels() << ")\n";
  std::cout << std::fixed << std::setprecision(4);
  const auto asks = b.asks(5);
  for (auto it = asks.rbegin(); it != asks.rend(); ++it) {
    std::cout << "  ask " << price_to_dollars(it->price) << " x " << it->qty << "\n";
  }
  for (const Level& l : b.bids(5)) {
    std::cout << "  bid " << price_to_dollars(l.price) << " x " << l.qty << "\n";
  }
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "usage: book_bench <itch-file> <SYMBOL|busiest> [runs]\n";
    return 2;
  }
  const std::string want = argv[2];
  const int runs = argc > 3 ? std::max(1, std::atoi(argv[3])) : 5;

  try {
    MappedFile file(argv[1]);

    SymbolCounter counter;
    itch::parse_stream(file.data(), file.size(), counter);
    const auto& counts = counter.counts();
    const auto& names = counter.names();

    std::vector<std::uint32_t> order(65536);
    std::iota(order.begin(), order.end(), 0u);
    std::partial_sort(order.begin(), order.begin() + 8, order.end(),
                      [&](std::uint32_t a, std::uint32_t b) { return counts[a] > counts[b]; });
    std::cout << "busiest symbols (book events):\n";
    for (std::size_t i = 0; i < 8; ++i) {
      if (counts[order[i]] == 0) break;
      std::cout << "  " << std::setw(8) << names[order[i]] << "  " << counts[order[i]] << "\n";
    }

    std::uint16_t locate = 0;
    bool found = false;
    if (want == "busiest") {
      locate = static_cast<std::uint16_t>(order[0]);
      found = counts[order[0]] > 0;
    } else {
      for (std::size_t i = 0; i < names.size(); ++i) {
        if (names[i] == want) {
          locate = static_cast<std::uint16_t>(i);
          found = true;
          break;
        }
      }
    }
    if (!found) {
      std::cerr << "symbol not found: " << want << "\n";
      return 1;
    }

    std::vector<Event> events;
    events.reserve(counts[locate]);
    EventRecorder rec(locate, events);
    itch::parse_stream(file.data(), file.size(), rec);
    std::cout << "\nsymbol " << names[locate] << ": " << events.size() << " events\n\n";

    // Verification pass (book grows freely): must reject nothing; records peak sizes.
    std::size_t peak_orders = 0;
    {
      OrderBook book;
      std::uint64_t rejected = 0;
      std::size_t peak_bids = 0, peak_asks = 0;
      for (std::size_t i = 0; i < events.size(); ++i) {
        if (!apply_event(book, events[i])) ++rejected;
        peak_orders = std::max(peak_orders, book.order_count());
        peak_bids = std::max(peak_bids, book.bid_levels());
        peak_asks = std::max(peak_asks, book.ask_levels());
        if (i == events.size() / 2) print_book(book, "mid-day snapshot");
      }
      std::cout << "\nrejected by book : " << rejected << "\n"
                << "peak open orders : " << peak_orders << "\n"
                << "peak bid levels  : " << peak_bids << "\n"
                << "peak ask levels  : " << peak_asks << "\n"
                << "timed runs pre-size the book to the observed peak\n\n";
    }

    std::vector<double> secs;
    std::size_t final_orders = 0;
    for (int r = 0; r < runs; ++r) {
      OrderBook book(peak_orders);
      const auto t0 = Clock::now();
      for (const Event& e : events) apply_event(book, e);
      const auto t1 = Clock::now();
      secs.push_back(std::chrono::duration<double>(t1 - t0).count());
      final_orders = book.order_count();
    }
    std::sort(secs.begin(), secs.end());
    const double med = secs[secs.size() / 2];
    const auto n = static_cast<double>(events.size());
    std::cout << std::fixed << std::setprecision(2) << "throughput (median of " << runs
              << " runs): " << n / med / 1e6 << " M events/s, " << med / n * 1e9
              << " ns/event  (best " << n / secs.front() / 1e6 << " M/s)\n"
              << "final open orders: " << final_orders << "\n\n";

    const double ghz = tsc_ghz();
    std::vector<std::uint32_t> overhead(200000);
    for (auto& x : overhead) {
      const std::uint64_t a = __rdtsc();
      const std::uint64_t b = __rdtsc();
      x = static_cast<std::uint32_t>(b - a);
    }
    std::sort(overhead.begin(), overhead.end());

    std::vector<std::uint32_t> lat(events.size());
    {
      OrderBook book(peak_orders);
      for (std::size_t i = 0; i < events.size(); ++i) {
        const std::uint64_t c0 = __rdtsc();
        apply_event(book, events[i]);
        const std::uint64_t c1 = __rdtsc();
        lat[i] = static_cast<std::uint32_t>(c1 - c0);
      }
    }
    std::sort(lat.begin(), lat.end());

    std::cout << "TSC " << std::setprecision(3) << ghz << " GHz, timer overhead (median) "
              << std::setprecision(1) << percentile_ns(overhead, 0.5, ghz) << " ns (not subtracted)\n"
              << "latency per event (ns):\n"
              << "  p50    " << percentile_ns(lat, 0.50, ghz) << "\n"
              << "  p90    " << percentile_ns(lat, 0.90, ghz) << "\n"
              << "  p99    " << percentile_ns(lat, 0.99, ghz) << "\n"
              << "  p99.9  " << percentile_ns(lat, 0.999, ghz) << "\n"
              << "  max    " << percentile_ns(lat, 1.0, ghz) << "\n";
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 1;
  }
  return 0;
}
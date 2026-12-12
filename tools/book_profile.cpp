// Usage: book_profile <itch-file> <SYMBOL> [passes=20]
// Replays one stock's events repeatedly; intended to be run under a profiler.

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "tickline/event.hpp"
#include "tickline/itch.hpp"
#include "tickline/mapped_file.hpp"
#include "tickline/order_book.hpp"

using namespace tickline;

namespace {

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

[[gnu::noinline]] std::size_t replay(const std::vector<Event>& events, OrderBook& book) {
  std::size_t ok = 0;
  for (const Event& e : events) {
    if (apply_event(book, e)) ++ok;
  }
  return ok;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "usage: book_profile <itch-file> <SYMBOL> [passes]\n";
    return 2;
  }
  const int passes = argc > 3 ? std::max(1, std::atoi(argv[3])) : 20;
  try {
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

    std::size_t peak = 0;
    {
      OrderBook book;
      for (const Event& e : events) {
        apply_event(book, e);
        peak = std::max(peak, book.order_count());
      }
    }

    std::size_t sink = 0;
    const auto t0 = std::chrono::steady_clock::now();
    for (int p = 0; p < passes; ++p) {
      OrderBook book(peak);
      sink += replay(events, book);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double secs = std::chrono::duration<double>(t1 - t0).count();
    const double total = static_cast<double>(events.size()) * passes;
    std::cout << events.size() << " events x " << passes << " passes: " << secs << " s, "
              << total / secs / 1e6 << " M events/s (checksum " << sink << ")\n";
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 1;
  }
  return 0;
}
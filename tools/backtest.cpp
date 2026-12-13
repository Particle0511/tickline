// Usage: backtest <itch-file> <SYMBOL> [threshold=0.7] [latency_us=100] [hold_ms=1000]
//                 [depth=3] [fee_per_share=0.003]
// Replays one stock through its order book and trades an order-book-imbalance signal.

#include <cstdint>
#include <cstdlib>
#include <exception>
#include <iomanip>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "tickline/backtest.hpp"
#include "tickline/itch.hpp"
#include "tickline/mapped_file.hpp"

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

struct Window {
  std::string name;
  Timestamp from;
  Timestamp to;
  bool invert;
};

void print_header() {
  std::cout << std::left << std::setw(30) << "window" << std::right << std::setw(8) << "trades"
            << std::setw(10) << "gross$" << std::setw(9) << "fees$" << std::setw(10) << "net$"
            << std::setw(11) << "mean$/trd" << std::setw(7) << "win%" << std::setw(8) << "t-stat"
            << std::setw(9) << "maxDD$" << std::setw(9) << "hold ms" << "\n";
}

void print_row(const std::string& name, const Summary& s) {
  std::cout << std::left << std::setw(30) << name << std::right << std::fixed << std::setw(8)
            << s.n << std::setprecision(2) << std::setw(10) << s.gross << std::setw(9) << s.fees
            << std::setw(10) << s.net << std::setprecision(3) << std::setw(11) << s.mean
            << std::setprecision(1) << std::setw(7) << s.win_rate * 100.0 << std::setprecision(2)
            << std::setw(8) << s.tstat << std::setw(9) << s.max_drawdown << std::setprecision(0)
            << std::setw(9) << s.avg_hold_ms << "\n";
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "usage: backtest <itch-file> <SYMBOL> [threshold] [latency_us] [hold_ms] [depth] "
                 "[fee_per_share]\n";
    return 2;
  }
  BacktestParams base;
  if (argc > 3) base.threshold = std::strtod(argv[3], nullptr);
  if (argc > 4) base.latency_ns = std::strtoull(argv[4], nullptr, 10) * 1000ULL;
  if (argc > 5) base.hold_ns = std::strtoull(argv[5], nullptr, 10) * 1'000'000ULL;
  if (argc > 6) base.depth = static_cast<std::size_t>(std::strtoull(argv[6], nullptr, 10));
  if (argc > 7) base.fee_per_share = std::strtod(argv[7], nullptr);

  try {
    MappedFile file(argv[1]);
    Finder finder(argv[2]);
    itch::parse_stream(file.data(), file.size(), finder);
    if (!finder.found()) {
      std::cerr << "symbol not found: " << argv[2] << "\n";
      return 1;
    }
    std::vector<TimedEvent> events;
    TimedEventRecorder rec(finder.locate(), events);
    itch::parse_stream(file.data(), file.size(), rec);

    // ITCH timestamps are nanoseconds since midnight, Eastern time.
    constexpr Timestamp kOpen = 34'200'000'000'000ULL;   // 09:30
    constexpr Timestamp kClose = 57'600'000'000'000ULL;  // 16:00
    constexpr Timestamp kMid = (kOpen + kClose) / 2;     // 12:45
    const std::vector<Window> windows = {
        {"first half (09:30-12:45)", kOpen, kMid, false},
        {"second half (12:45-16:00)", kMid, kClose, false},
        {"full day", kOpen, kClose, false},
        {"full day, signal INVERTED", kOpen, kClose, true},
    };

    std::cout << argv[2] << ": " << events.size() << " book events\n"
              << "params: lot " << base.lot << ", depth " << base.depth << ", threshold "
              << base.threshold << ", latency " << base.latency_ns / 1000 << " us, hold "
              << base.hold_ns / 1'000'000 << " ms, max spread $"
              << price_to_dollars(base.max_spread) << ", fee $" << base.fee_per_share
              << "/share/side\n\n";
    print_header();

    BacktestResult full;
    for (const Window& w : windows) {
      BacktestParams p = base;
      p.trade_from = w.from;
      p.trade_to = w.to;
      p.invert = w.invert;
      BacktestResult r = Backtester(p).run(events);
      print_row(w.name, summarize(r.trades));
      if (w.name == "full day") full = std::move(r);
    }

    std::cout << "\nfull-day counters: book rejects " << full.book_rejects
              << " (must be 0), entries with too little depth " << full.entry_no_liquidity
              << ", exit retries " << full.exit_retries << ", unclosed at end " << full.unclosed
              << "\n\nSimulation only: single-exchange book, taker orders, fills assume the displayed "
                 "liquidity with no market impact, fee level is an assumption. Not evidence of "
                 "profitability.\n";
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 1;
  }
  return 0;
}
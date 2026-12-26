// Usage: queue_probe <itch-file> <SYMBOL> [interval_ms=1000] [ttl_ms=5000] [latency_us=100] [lot=100]
//                    [strict_trade_through=1]
// Posts a passive probe order on each side at the best price every interval, cancels it after
// ttl if unfilled, and reports how often probes fill as a function of queue position when they
// joined the line. A model sanity check, NOT a strategy: no PnL is claimed.

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <exception>
#include <iomanip>
#include <iostream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "tickline/backtest.hpp"
#include "tickline/event.hpp"
#include "tickline/fill_simulator.hpp"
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

struct Bucket {
  Bucket(const char* l, std::uint64_t from, std::uint64_t to) : label(l), lo(from), hi(to) {}
  const char* label;
  std::uint64_t lo;  // inclusive
  std::uint64_t hi;  // exclusive
  std::size_t orders = 0;
  std::size_t any_fill = 0;
  std::size_t full_fill = 0;
  std::vector<double> ms_to_first_fill;
};

double median(std::vector<double> v) {
  if (v.empty()) return 0.0;
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) {
    std::cerr << "usage: queue_probe <itch-file> <SYMBOL> [interval_ms] [ttl_ms] [latency_us] [lot] "
                 "[strict_trade_through 0|1]\n";
    return 2;
  }
  const Timestamp interval = (argc > 3 ? std::strtoull(argv[3], nullptr, 10) : 1000ULL) * 1'000'000ULL;
  const Timestamp ttl = (argc > 4 ? std::strtoull(argv[4], nullptr, 10) : 5000ULL) * 1'000'000ULL;
  const Timestamp latency = (argc > 5 ? std::strtoull(argv[5], nullptr, 10) : 100ULL) * 1'000ULL;
  const Qty lot = argc > 6 ? static_cast<Qty>(std::strtoull(argv[6], nullptr, 10)) : Qty{100};
  const bool strict = argc > 7 ? std::strtoull(argv[7], nullptr, 10) != 0 : true;
  constexpr Price kMaxSpread = 500;  // $0.05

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

    // ITCH timestamps: ns since midnight, Eastern time.
    constexpr Timestamp kOpen = 34'200'000'000'000ULL;   // 09:30
    constexpr Timestamp kClose = 57'600'000'000'000ULL;  // 16:00

    OrderBook book;
    FillSimulator sim(SimConfig{latency, 0.0, strict});
    struct Probe {
      std::uint64_t id;
      Timestamp cancel_at;
    };
    std::vector<Probe> probes;
    std::deque<std::size_t> due;
    Timestamp next_probe = kOpen;
    std::uint64_t book_rejects = 0;

    for (const TimedEvent& te : events) {
      sim.on_event(book, te.ev, te.ts);
      if (!apply_event(book, te.ev)) ++book_rejects;

      while (!due.empty() && probes[due.front()].cancel_at <= te.ts) {
        sim.request_cancel(probes[due.front()].id, te.ts);
        due.pop_front();
      }
      if (te.ts >= next_probe && te.ts + ttl < kClose) {
        const auto bid = book.best_bid();
        const auto ask = book.best_ask();
        if (bid && ask && ask->price > bid->price && ask->price - bid->price <= kMaxSpread) {
          probes.push_back(Probe{sim.submit(Side::Buy, bid->price, lot, te.ts), te.ts + ttl});
          due.push_back(probes.size() - 1);
          probes.push_back(Probe{sim.submit(Side::Sell, ask->price, lot, te.ts), te.ts + ttl});
          due.push_back(probes.size() - 1);
          next_probe = te.ts + interval;
        }
      }
    }

    std::unordered_map<std::uint64_t, Timestamp> first_fill;
    for (const Fill& f : sim.fills()) first_fill.emplace(f.order_id, f.ts);  // keeps the first

    std::vector<Bucket> buckets;
    buckets.emplace_back("0 (front of line)", 0, 1);
    buckets.emplace_back("1 - 199", 1, 200);
    buckets.emplace_back("200 - 999", 200, 1000);
    buckets.emplace_back("1000 - 4999", 1000, 5000);
    buckets.emplace_back("5000 or more", 5000, ~std::uint64_t{0});

    std::size_t sent = 0, rejected = 0, unfinished = 0;
    std::size_t bid_n = 0, bid_fill = 0, ask_n = 0, ask_fill = 0;
    for (const Probe& p : probes) {
      ++sent;
      const SimOrder& o = sim.order(p.id);
      if (o.state == OrderState::Rejected) {
        ++rejected;
        continue;
      }
      if (o.state == OrderState::Sent) {  // data ended before it arrived
        ++unfinished;
        continue;
      }
      if (o.state == OrderState::Working || o.state == OrderState::PartiallyFilled) ++unfinished;
      const bool any = o.remaining < o.qty;
      const bool full = o.remaining == 0;
      (o.side == Side::Buy ? bid_n : ask_n) += 1;
      if (any) (o.side == Side::Buy ? bid_fill : ask_fill) += 1;
      for (Bucket& b : buckets) {
        if (o.initial_ahead >= b.lo && o.initial_ahead < b.hi) {
          ++b.orders;
          if (any) ++b.any_fill;
          if (full) ++b.full_fill;
          if (any) {
            const auto it = first_fill.find(o.id);
            if (it != first_fill.end()) {
              b.ms_to_first_fill.push_back(static_cast<double>(it->second - o.arrive_ts) / 1e6);
            }
          }
          break;
        }
      }
    }

    std::cout << argv[2] << ": " << events.size() << " book events, book rejects " << book_rejects
              << " (must be 0)\n"
              << "probes: " << lot << " shares at the best bid and best ask every "
              << interval / 1'000'000ULL << " ms, cancelled after " << ttl / 1'000'000ULL
              << " ms, latency " << latency / 1000 << " us, trade-through fills "
              << (strict ? "need an empty line ahead (strict)" : "allowed with orders ahead (lenient)")
              << "\n\n"
              << std::left << std::setw(22) << "shares ahead at join" << std::right << std::setw(9)
              << "orders" << std::setw(11) << "any fill" << std::setw(11) << "full fill"
              << std::setw(20) << "median ms to fill" << "\n";
    for (const Bucket& b : buckets) {
      std::cout << std::left << std::setw(22) << b.label << std::right << std::setw(9) << b.orders;
      if (b.orders == 0) {
        std::cout << std::setw(11) << "-" << std::setw(11) << "-" << std::setw(20) << "-" << "\n";
        continue;
      }
      const auto n = static_cast<double>(b.orders);
      std::cout << std::fixed << std::setprecision(1) << std::setw(10)
                << 100.0 * static_cast<double>(b.any_fill) / n << "%" << std::setw(10)
                << 100.0 * static_cast<double>(b.full_fill) / n << "%";
      if (b.ms_to_first_fill.empty()) {
        std::cout << std::setw(20) << "-" << "\n";
      } else {
        std::cout << std::setprecision(0) << std::setw(20) << median(b.ms_to_first_fill) << "\n";
      }
    }
    std::cout << std::fixed << std::setprecision(1) << "\nbids filled "
              << (bid_n ? 100.0 * static_cast<double>(bid_fill) / static_cast<double>(bid_n) : 0.0)
              << "% of " << bid_n << ", asks filled "
              << (ask_n ? 100.0 * static_cast<double>(ask_fill) / static_cast<double>(ask_n) : 0.0)
              << "% of " << ask_n << "\n"
              << "sent " << sent << ", rejected as marketable " << rejected
              << ", not finished when the data ended " << unfinished << "\n"
              << "late cancels " << sim.late_cancels() << ", FIFO violations in the feed "
              << sim.fifo_violations() << ", price-priority violations in the feed "
              << sim.price_priority_violations() << ", trade-through fills "
              << std::count_if(sim.fills().begin(), sim.fills().end(),
                               [](const Fill& f) { return f.trade_through; })
              << " of " << sim.fills().size() << " fills\n\n"
              << "Model: post-only, no market impact, fills only from observed executions at our "
                 "price or through it, latency as shown. Not a profitability result.\n";
  } catch (const std::exception& e) {
    std::cerr << "error: " << e.what() << "\n";
    return 1;
  }
  return 0;
}
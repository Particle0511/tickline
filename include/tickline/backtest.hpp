#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include "tickline/event.hpp"
#include "tickline/itch.hpp"
#include "tickline/order_book.hpp"
#include "tickline/types.hpp"

namespace tickline {

struct TimedEvent {
  Event ev;
  Timestamp ts;
};

// Records the events of ONE stock with their ITCH timestamps.
class TimedEventRecorder : public itch::NullHandler {
 public:
  TimedEventRecorder(std::uint16_t locate, std::vector<TimedEvent>& out)
      : locate_(locate), out_(out) {}

  void on_add(const itch::AddOrder& m) {
    if (m.locate == locate_) {
      out_.push_back(TimedEvent{Event{m.id, 0, m.price, m.qty, EventType::Add, m.side}, m.ts});
    }
  }
  void on_execute(const itch::OrderExecuted& m) {
    if (m.locate == locate_) {
      out_.push_back(TimedEvent{Event{m.id, 0, 0, m.qty, EventType::Execute, Side::Buy}, m.ts});
    }
  }
  void on_cancel(const itch::OrderCancel& m) {
    if (m.locate == locate_) {
      out_.push_back(TimedEvent{Event{m.id, 0, 0, m.qty, EventType::Cancel, Side::Buy}, m.ts});
    }
  }
  void on_delete(const itch::OrderDelete& m) {
    if (m.locate == locate_) {
      out_.push_back(TimedEvent{Event{m.id, 0, 0, 0, EventType::Delete, Side::Buy}, m.ts});
    }
  }
  void on_replace(const itch::OrderReplace& m) {
    if (m.locate == locate_) {
      out_.push_back(
          TimedEvent{Event{m.old_id, m.new_id, m.price, m.qty, EventType::Replace, Side::Buy}, m.ts});
    }
  }

 private:
  std::uint16_t locate_;
  std::vector<TimedEvent>& out_;
};

struct BacktestParams {
  Qty lot = 100;
  std::size_t depth = 3;     // book levels per side used by the signal
  double threshold = 0.7;    // |imbalance| needed to trade
  Price max_spread = 500;    // in 1e-4 dollars: 500 = $0.05
  Timestamp latency_ns = 100'000;
  Timestamp hold_ns = 1'000'000'000;
  double fee_per_share = 0.003;  // assumption: a typical taker fee, per share per side
  Timestamp trade_from = 0;      // new entries only inside [trade_from, trade_to)
  Timestamp trade_to = std::numeric_limits<Timestamp>::max();
  bool invert = false;           // control run: trade against the signal
};

struct Trade {
  Timestamp entry_ts;
  Timestamp exit_ts;
  int dir;  // +1 long, -1 short
  double entry_px;
  double exit_px;
  double gross;
  double fees;
  double net() const { return gross - fees; }
};

struct BacktestResult {
  std::vector<Trade> trades;
  std::uint64_t book_rejects = 0;       // must be 0 on clean data
  std::uint64_t entry_no_liquidity = 0;  // entry orders that found too little depth
  std::uint64_t exit_retries = 0;        // exit attempts that found too little depth
  std::uint64_t unclosed = 0;            // position still open at end of data
};

struct Summary {
  std::size_t n = 0;
  double gross = 0;
  double fees = 0;
  double net = 0;
  double mean = 0;
  double stddev = 0;
  double tstat = 0;
  double win_rate = 0;
  double max_drawdown = 0;  // on cumulative net PnL, in dollars
  double avg_hold_ms = 0;
};

inline Summary summarize(const std::vector<Trade>& trades) {
  Summary s;
  s.n = trades.size();
  if (trades.empty()) return s;
  double cum = 0;
  double peak = 0;
  double hold_ms = 0;
  std::size_t wins = 0;
  for (const Trade& t : trades) {
    const double pnl = t.net();
    s.gross += t.gross;
    s.fees += t.fees;
    s.net += pnl;
    cum += pnl;
    peak = std::max(peak, cum);
    s.max_drawdown = std::max(s.max_drawdown, peak - cum);
    if (pnl > 0) ++wins;
    hold_ms += static_cast<double>(t.exit_ts - t.entry_ts) / 1e6;
  }
  const auto cnt = static_cast<double>(s.n);
  s.mean = s.net / cnt;
  double sum_sq = 0;
  for (const Trade& t : trades) {
    const double d = t.net() - s.mean;
    sum_sq += d * d;
  }
  if (s.n > 1) {
    s.stddev = std::sqrt(sum_sq / (cnt - 1.0));
    if (s.stddev > 0) s.tstat = s.mean / (s.stddev / std::sqrt(cnt));
  }
  s.win_rate = static_cast<double>(wins) / cnt;
  s.avg_hold_ms = hold_ms / cnt;
  return s;
}

class Backtester {
 public:
  explicit Backtester(BacktestParams p) : p_(p) {}

  BacktestResult run(const std::vector<TimedEvent>& events) const {
    BacktestResult res;
    OrderBook book;
    Pending pend;
    int pos = 0;  // +1 long, -1 short, 0 flat
    Timestamp entry_ts = 0;
    double entry_px = 0;

    for (const TimedEvent& te : events) {
      // A pending order fills against the book as it stood BEFORE this event.
      if (pend.active && te.ts >= pend.arrival) {
        pend.active = false;
        const std::vector<Level> levels =
            pend.side == Side::Buy ? book.asks(kWalkDepth) : book.bids(kWalkDepth);
        const std::optional<double> px = walk(levels, p_.lot);
        if (!pend.exit) {
          if (px) {
            pos = pend.side == Side::Buy ? 1 : -1;
            entry_px = *px;
            entry_ts = pend.arrival;
          } else {
            ++res.entry_no_liquidity;
          }
        } else if (px) {
          const double gross = pos * (*px - entry_px) * static_cast<double>(p_.lot);
          const double fees = 2.0 * p_.fee_per_share * static_cast<double>(p_.lot);
          res.trades.push_back(Trade{entry_ts, pend.arrival, pos, entry_px, *px, gross, fees});
          pos = 0;
        } else {
          ++res.exit_retries;
        }
      }

      if (!apply_event(book, te.ev)) ++res.book_rejects;
      if (pend.active) continue;

      if (pos != 0) {
        if (te.ts >= entry_ts + p_.hold_ns) {
          pend = Pending{true, true, pos > 0 ? Side::Sell : Side::Buy, te.ts + p_.latency_ns};
        }
        continue;
      }
      if (te.ts < p_.trade_from || te.ts >= p_.trade_to) continue;

      const std::vector<Level> bids = book.bids(p_.depth);
      const std::vector<Level> asks = book.asks(p_.depth);
      if (bids.empty() || asks.empty()) continue;
      if (asks[0].price <= bids[0].price || asks[0].price - bids[0].price > p_.max_spread) continue;

      const double imb = imbalance(bids, asks);
      if (imb >= p_.threshold || imb <= -p_.threshold) {
        Side s = imb > 0 ? Side::Buy : Side::Sell;
        if (p_.invert) s = opposite(s);
        pend = Pending{true, false, s, te.ts + p_.latency_ns};
      }
    }
    if (pos != 0) ++res.unclosed;
    return res;
  }

 private:
  static constexpr std::size_t kWalkDepth = 10;

  struct Pending {
    bool active = false;
    bool exit = false;
    Side side = Side::Buy;
    Timestamp arrival = 0;
  };

  static double imbalance(const std::vector<Level>& bids, const std::vector<Level>& asks) {
    double bq = 0;
    double aq = 0;
    for (const Level& l : bids) bq += static_cast<double>(l.qty);
    for (const Level& l : asks) aq += static_cast<double>(l.qty);
    const double total = bq + aq;
    return total > 0 ? (bq - aq) / total : 0.0;
  }

  // Average price in dollars for `lot` shares across the given levels; nullopt if too thin.
  static std::optional<double> walk(const std::vector<Level>& levels, Qty lot) {
    Qty need = lot;
    double cost = 0;
    for (const Level& l : levels) {
      const Qty take = std::min(need, l.qty);
      cost += price_to_dollars(l.price) * static_cast<double>(take);
      need -= take;
      if (need == 0) return cost / static_cast<double>(lot);
    }
    return std::nullopt;
  }

  BacktestParams p_;
};

}  // namespace tickline
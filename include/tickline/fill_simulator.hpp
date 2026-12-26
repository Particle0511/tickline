#pragma once

// Passive-order fill simulator driven by queue position.
//
// Our simulated orders are post-only limit orders. They live outside the real book (the feed
// is never changed by us) and track the shares queued ahead of them:
//   * When an order arrives (submit time + latency) it joins the BACK of the real line at its
//     price; the ids and sizes of the orders in front of it are snapshotted.
//   * A cancel, delete, replace or execution of an order in that snapshot reduces `ahead`.
//   * An execution of an order that is NOT in the snapshot (it arrived after us) fills us, but
//     only if nothing is left ahead of us. If something is still ahead, the feed broke strict
//     FIFO; we count a violation and do not fill (conservative).
//   * An execution at a strictly worse price on our side (a trade through our price) means the
//     market swept our level, so it fills the whole remaining quantity at our limit price.
//     In a real book that can only happen once the orders ahead of us are gone. If orders are
//     still ahead, the feed contradicts price priority: we count it, and with
//     strict_trade_through (the default) we do not fill.
// Assumptions: no market impact, fills only at our limit price, fills only from observed
// executions, and the events passed in are valid (the book accepts them).
//
// Usage: call on_event(book, event, ts) for every feed event BEFORE applying it to `book`.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <queue>
#include <unordered_map>
#include <utility>
#include <vector>

#include "tickline/event.hpp"
#include "tickline/order_book.hpp"
#include "tickline/types.hpp"

namespace tickline {

enum class OrderState : std::uint8_t { Sent, Working, PartiallyFilled, Filled, Cancelled, Rejected };
enum class RejectReason : std::uint8_t { None, ZeroQty, WouldCross };

struct SimOrder {
  std::uint64_t id = 0;
  Side side = Side::Buy;
  Price price = 0;
  Qty qty = 0;
  Qty remaining = 0;
  OrderState state = OrderState::Sent;
  RejectReason reject = RejectReason::None;
  Timestamp submit_ts = 0;
  Timestamp arrive_ts = 0;
  Timestamp done_ts = 0;
  std::uint64_t initial_ahead = 0;  // shares in front of us when we joined the line
  std::uint64_t ahead = 0;          // shares in front of us now
};

struct Fill {
  std::uint64_t order_id;
  Timestamp ts;
  Qty qty;
  Price price;
  bool trade_through;
};

struct SimConfig {
  Timestamp latency_ns = 100'000;  // submit -> arrival, and cancel request -> arrival
  double fee_per_share = 0.0;      // per share filled; negative = rebate
  bool strict_trade_through = true;  // trade-through fills need the line ahead of us to be empty
};

class FillSimulator {
 public:
  explicit FillSimulator(SimConfig cfg = {}) : cfg_(cfg) {}

  // Returns the order id (1, 2, 3, ...). The order reaches the book at now + latency.
  std::uint64_t submit(Side side, Price price, Qty qty, Timestamp now) {
    Slot s;
    SimOrder& o = s.o;
    o.id = slots_.size() + 1;
    o.side = side;
    o.price = price;
    o.qty = qty;
    o.remaining = qty;
    o.submit_ts = now;
    const std::uint64_t id = o.id;
    if (qty == 0) {
      o.state = OrderState::Rejected;
      o.reject = RejectReason::ZeroQty;
      o.done_ts = now;
      ++rejected_zero_qty_;
      slots_.push_back(std::move(s));
      return id;
    }
    slots_.push_back(std::move(s));
    pending_.push(Pending{now + cfg_.latency_ns, seq_++, false, id});
    return id;
  }

  // Returns false if the order is unknown or already finished. Otherwise the cancel reaches
  // the book at now + latency (it can lose the race against a fill).
  bool request_cancel(std::uint64_t id, Timestamp now) {
    if (id == 0 || id > slots_.size()) return false;
    const OrderState st = slots_[id - 1].o.state;
    if (st != OrderState::Sent && st != OrderState::Working && st != OrderState::PartiallyFilled) {
      return false;
    }
    pending_.push(Pending{now + cfg_.latency_ns, seq_++, true, id});
    return true;
  }

  // Process submits and cancels whose arrival time is <= ts, against the book as it stands.
  void advance(const OrderBook& book, Timestamp ts) {
    while (!pending_.empty() && pending_.top().arrival <= ts) {
      const Pending p = pending_.top();
      pending_.pop();
      if (p.is_cancel) {
        arrive_cancel(p);
      } else {
        arrive_order(book, p);
      }
    }
  }

  // Call for every feed event, before applying it to `book`.
  void on_event(const OrderBook& book, const Event& ev, Timestamp ts) {
    advance(book, ts);
    if (working_.empty()) return;
    if (ev.type == EventType::Add) return;
    const std::optional<OrderBook::OrderInfo> info = book.order_info(ev.id);
    if (!info) return;

    Qty removed = 0;
    switch (ev.type) {
      case EventType::Execute:
      case EventType::Cancel:
        if (ev.qty == 0 || ev.qty > info->qty) return;
        removed = ev.qty;
        break;
      case EventType::Delete:
      case EventType::Replace:
        removed = info->qty;
        break;
      case EventType::Add:
        return;
    }
    const bool is_exec = ev.type == EventType::Execute;

    for (const std::uint64_t id : working_) {
      Slot& s = slots_[id - 1];
      SimOrder& o = s.o;
      if (o.side != info->side) continue;
      const bool worse = o.side == Side::Buy ? info->price < o.price : info->price > o.price;
      if (info->price == o.price) {
        const auto it = s.ahead_orders.find(ev.id);
        if (it != s.ahead_orders.end()) {
          const Qty take = std::min(removed, it->second);
          o.ahead -= take;
          it->second -= take;
          if (it->second == 0) s.ahead_orders.erase(it);
        } else if (is_exec) {
          if (o.ahead == 0) {
            fill(s, std::min(removed, o.remaining), ts, false);
          } else {
            ++fifo_violations_;
          }
        }
      } else if (worse && is_exec) {
        if (o.ahead > 0) {
          ++price_priority_violations_;
          if (cfg_.strict_trade_through) continue;
        }
        fill(s, o.remaining, ts, true);
      }
    }
    std::erase_if(working_, [this](std::uint64_t id) {
      const OrderState st = slots_[id - 1].o.state;
      return st != OrderState::Working && st != OrderState::PartiallyFilled;
    });
  }

  const SimOrder& order(std::uint64_t id) const { return slots_[id - 1].o; }
  std::size_t order_count() const noexcept { return slots_.size(); }
  const std::vector<Fill>& fills() const noexcept { return fills_; }

  std::int64_t position() const noexcept { return position_; }
  double cash() const noexcept { return cash_; }
  double mark_pnl(double mid_dollars) const noexcept {
    return cash_ + static_cast<double>(position_) * mid_dollars;
  }

  std::uint64_t fifo_violations() const noexcept { return fifo_violations_; }
  std::uint64_t price_priority_violations() const noexcept { return price_priority_violations_; }
  std::uint64_t late_cancels() const noexcept { return late_cancels_; }
  std::uint64_t rejected_would_cross() const noexcept { return rejected_cross_; }
  std::uint64_t rejected_zero_qty() const noexcept { return rejected_zero_qty_; }

 private:
  struct Slot {
    SimOrder o;
    std::unordered_map<OrderId, Qty> ahead_orders;  // orders in front of us -> remaining qty
  };

  struct Pending {
    Timestamp arrival;
    std::uint64_t seq;
    bool is_cancel;
    std::uint64_t id;
    bool operator>(const Pending& r) const {
      return arrival != r.arrival ? arrival > r.arrival : seq > r.seq;
    }
  };

  void arrive_order(const OrderBook& book, const Pending& p) {
    Slot& s = slots_[p.id - 1];
    SimOrder& o = s.o;
    if (o.state != OrderState::Sent) return;
    const auto bid = book.best_bid();
    const auto ask = book.best_ask();
    const bool crosses = o.side == Side::Buy ? (ask && o.price >= ask->price)
                                             : (bid && o.price <= bid->price);
    if (crosses) {
      o.state = OrderState::Rejected;
      o.reject = RejectReason::WouldCross;
      o.done_ts = p.arrival;
      ++rejected_cross_;
      return;
    }
    std::uint64_t ahead = 0;
    for (const QueuedOrder& q : book.queue_at(o.side, o.price)) {
      s.ahead_orders.emplace(q.id, q.qty);
      ahead += q.qty;
    }
    o.ahead = ahead;
    o.initial_ahead = ahead;
    o.arrive_ts = p.arrival;
    o.state = OrderState::Working;
    working_.push_back(o.id);
  }

  void arrive_cancel(const Pending& p) {
    Slot& s = slots_[p.id - 1];
    SimOrder& o = s.o;
    switch (o.state) {
      case OrderState::Sent:
      case OrderState::Working:
      case OrderState::PartiallyFilled:
        o.state = OrderState::Cancelled;
        o.done_ts = p.arrival;
        s.ahead_orders.clear();
        std::erase(working_, o.id);
        break;
      default:
        ++late_cancels_;  // already filled, rejected or cancelled
        break;
    }
  }

  void fill(Slot& s, Qty q, Timestamp ts, bool trade_through) {
    SimOrder& o = s.o;
    q = std::min(q, o.remaining);
    if (q == 0) return;
    o.remaining -= q;
    if (o.remaining == 0) {
      o.state = OrderState::Filled;
      o.done_ts = ts;
      o.ahead = 0;
      s.ahead_orders.clear();
    } else {
      o.state = OrderState::PartiallyFilled;
      if (trade_through) o.ahead = 0;
    }
    const double notional = price_to_dollars(o.price) * static_cast<double>(q);
    if (o.side == Side::Buy) {
      position_ += static_cast<std::int64_t>(q);
      cash_ -= notional;
    } else {
      position_ -= static_cast<std::int64_t>(q);
      cash_ += notional;
    }
    cash_ -= cfg_.fee_per_share * static_cast<double>(q);
    fills_.push_back(Fill{o.id, ts, q, o.price, trade_through});
  }

  SimConfig cfg_;
  std::vector<Slot> slots_;
  std::vector<std::uint64_t> working_;
  std::priority_queue<Pending, std::vector<Pending>, std::greater<Pending>> pending_;
  std::uint64_t seq_ = 0;
  std::vector<Fill> fills_;
  std::int64_t position_ = 0;
  double cash_ = 0.0;
  std::uint64_t fifo_violations_ = 0;
  std::uint64_t price_priority_violations_ = 0;
  std::uint64_t late_cancels_ = 0;
  std::uint64_t rejected_cross_ = 0;
  std::uint64_t rejected_zero_qty_ = 0;
};

}  // namespace tickline
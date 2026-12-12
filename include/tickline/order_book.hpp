#pragma once

// Passive limit order book for replaying a feed: applies events, does no matching.
// Each side is one contiguous vector of levels with the BEST price at the back,
// so activity near the top of the book shifts almost nothing. Orders are found
// through a flat open-addressing table (OrderTable).
// OrderId UINT64_MAX is reserved (empty-slot marker in the table).

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "tickline/order_table.hpp"
#include "tickline/types.hpp"

namespace tickline {

class OrderBook {
 public:
  // expected_orders: peak number of simultaneously open orders (pre-sizes the table).
  explicit OrderBook(std::size_t expected_orders = 0) : orders_(expected_orders) {}

  // Mutators return false and change nothing if the operation is invalid.
  bool add(OrderId id, Side side, Price price, Qty qty) {
    if (qty == 0) return false;
    if (!orders_.insert(id, side, price, qty)) return false;
    Levels& v = levels(side);
    const auto lv = locate(v, side, price);
    if (lv != v.end() && lv->price == price) {
      lv->qty += qty;
      ++lv->orders;
    } else {
      v.insert(lv, PriceLevel{price, qty, 1});
    }
    return true;
  }

  bool cancel(OrderId id, Qty qty) { return reduce(id, qty); }
  bool execute(OrderId id, Qty qty) { return reduce(id, qty); }

  bool remove(OrderId id) {
    Entry* e = orders_.find(id);
    if (e == nullptr) return false;
    return reduce_entry(e, e->qty);
  }

  bool replace(OrderId old_id, OrderId new_id, Price price, Qty qty) {
    if (qty == 0 || new_id == OrderTable::kEmptyKey) return false;
    Entry* e = orders_.find(old_id);
    if (e == nullptr) return false;
    if (new_id != old_id && orders_.contains(new_id)) return false;
    const Side side = e->side;
    reduce_entry(e, e->qty);
    return add(new_id, side, price, qty);
  }

  std::optional<Level> best_bid() const {
    if (bids_.empty()) return std::nullopt;
    return Level{bids_.back().price, bids_.back().qty};
  }
  std::optional<Level> best_ask() const {
    if (asks_.empty()) return std::nullopt;
    return Level{asks_.back().price, asks_.back().qty};
  }

  // Top `depth` levels, best first.
  std::vector<Level> bids(std::size_t depth) const { return top(bids_, depth); }
  std::vector<Level> asks(std::size_t depth) const { return top(asks_, depth); }

  Qty qty_at(Side side, Price price) const {
    const Levels& v = levels(side);
    const auto lv = locate(v, side, price);
    return (lv != v.end() && lv->price == price) ? lv->qty : Qty{0};
  }

  std::size_t order_count() const noexcept { return orders_.size(); }
  std::size_t bid_levels() const noexcept { return bids_.size(); }
  std::size_t ask_levels() const noexcept { return asks_.size(); }

 private:
  using Entry = OrderTable::Entry;

  struct PriceLevel {
    Price price;
    Qty qty;
    std::uint32_t orders;
  };
  using Levels = std::vector<PriceLevel>;

  Levels& levels(Side s) noexcept { return s == Side::Buy ? bids_ : asks_; }
  const Levels& levels(Side s) const noexcept { return s == Side::Buy ? bids_ : asks_; }

  // Bids ascending, asks descending (best last). Returns the first level not
  // before `price` in that ordering. Explicit return type: it is called above.
  template <class Vec>
  static auto locate(Vec& v, Side side, Price price) -> decltype(v.begin()) {
    if (side == Side::Buy) {
      return std::lower_bound(v.begin(), v.end(), price,
                              [](const PriceLevel& l, Price p) { return l.price < p; });
    }
    return std::lower_bound(v.begin(), v.end(), price,
                            [](const PriceLevel& l, Price p) { return l.price > p; });
  }

  bool reduce(OrderId id, Qty qty) {
    Entry* e = orders_.find(id);
    if (e == nullptr || qty == 0 || qty > e->qty) return false;
    return reduce_entry(e, qty);
  }

  // Precondition: 0 < qty <= e->qty. `e` is invalid afterwards.
  bool reduce_entry(Entry* e, Qty qty) {
    Levels& v = levels(e->side);
    const auto lv = locate(v, e->side, e->price);
    assert(lv != v.end() && lv->price == e->price);
    lv->qty -= qty;
    e->qty -= qty;
    if (e->qty == 0) {
      --lv->orders;
      orders_.erase(e);
      if (lv->orders == 0) v.erase(lv);
    }
    return true;
  }

  static std::vector<Level> top(const Levels& v, std::size_t depth) {
    std::vector<Level> out;
    out.reserve(std::min(depth, v.size()));
    for (auto it = v.rbegin(); it != v.rend() && out.size() < depth; ++it) {
      out.push_back(Level{it->price, it->qty});
    }
    return out;
  }

  OrderTable orders_;
  Levels bids_;
  Levels asks_;
};

}  // namespace tickline
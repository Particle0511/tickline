#pragma once

// Simple, obviously-correct order book used ONLY as a test oracle.
// It favours clarity over speed: std::map + std::unordered_map.

#include <algorithm>
#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <vector>

#include "tickline/types.hpp"

namespace tickline {

struct Level {
  Price price{};
  Qty qty{};
  friend bool operator==(const Level&, const Level&) = default;
};

class ReferenceBook {
 public:
  // Each mutating call returns false (and changes nothing) if it is invalid.
  bool add(OrderId id, Side side, Price price, Qty qty) {
    if (qty == 0 || orders_.contains(id)) return false;
    orders_.emplace(id, Order{side, price, qty});
    level_map_add(side, price, qty);
    return true;
  }

  // Reduce an order's quantity by `qty`; removes the order if it reaches zero.
  bool cancel(OrderId id, Qty qty) { return reduce(id, qty); }

  // An execution reduces the resting order exactly like a partial cancel.
  bool execute(OrderId id, Qty qty) { return reduce(id, qty); }

  bool remove(OrderId id) {
    auto it = orders_.find(id);
    if (it == orders_.end()) return false;
    level_map_sub(it->second.side, it->second.price, it->second.qty);
    orders_.erase(it);
    return true;
  }

  // Delete old order, add a new one on the same side (loses queue priority).
  bool replace(OrderId old_id, OrderId new_id, Price price, Qty qty) {
    auto it = orders_.find(old_id);
    if (it == orders_.end() || qty == 0) return false;
    if (new_id != old_id && orders_.contains(new_id)) return false;
    const Side side = it->second.side;
    remove(old_id);
    return add(new_id, side, price, qty);
  }

  std::optional<Level> best_bid() const {
    if (bids_.empty()) return std::nullopt;
    return Level{bids_.begin()->first, bids_.begin()->second};
  }
  std::optional<Level> best_ask() const {
    if (asks_.empty()) return std::nullopt;
    return Level{asks_.begin()->first, asks_.begin()->second};
  }

  // Top `depth` levels, best price first.
  std::vector<Level> bids(std::size_t depth) const { return top(bids_, depth); }
  std::vector<Level> asks(std::size_t depth) const { return top(asks_, depth); }

  Qty qty_at(Side side, Price price) const {
    return side == Side::Buy ? lookup(bids_, price) : lookup(asks_, price);
  }

  std::size_t order_count() const noexcept { return orders_.size(); }
  std::size_t bid_levels() const noexcept { return bids_.size(); }
  std::size_t ask_levels() const noexcept { return asks_.size(); }

 private:
  struct Order {
    Side side;
    Price price;
    Qty qty;
  };
  using BidMap = std::map<Price, Qty, std::greater<Price>>;  // best = highest
  using AskMap = std::map<Price, Qty>;                       // best = lowest

  bool reduce(OrderId id, Qty qty) {
    auto it = orders_.find(id);
    if (it == orders_.end() || qty == 0 || qty > it->second.qty) return false;
    level_map_sub(it->second.side, it->second.price, qty);
    it->second.qty -= qty;
    if (it->second.qty == 0) orders_.erase(it);
    return true;
  }

  void level_map_add(Side side, Price price, Qty qty) {
    if (side == Side::Buy) {
      bids_[price] += qty;
    } else {
      asks_[price] += qty;
    }
  }

  void level_map_sub(Side side, Price price, Qty qty) {
    if (side == Side::Buy) {
      sub(bids_, price, qty);
    } else {
      sub(asks_, price, qty);
    }
  }

  template <class Map>
  static void sub(Map& m, Price price, Qty qty) {
    auto it = m.find(price);
    it->second -= qty;  // the level must exist if the order does
    if (it->second == 0) m.erase(it);
  }

  template <class Map>
  static Qty lookup(const Map& m, Price price) {
    auto it = m.find(price);
    return it == m.end() ? Qty{0} : it->second;
  }

  template <class Map>
  static std::vector<Level> top(const Map& m, std::size_t depth) {
    std::vector<Level> out;
    out.reserve(std::min(depth, m.size()));
    for (auto it = m.begin(); it != m.end() && out.size() < depth; ++it) {
      out.push_back(Level{it->first, it->second});
    }
    return out;
  }

  std::unordered_map<OrderId, Order> orders_;
  BidMap bids_;
  AskMap asks_;
};

}  
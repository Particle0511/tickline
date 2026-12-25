#pragma once

// Simple, obviously-correct book. Test oracle only.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

#include "tickline/types.hpp"

namespace tickline {

class ReferenceBook {
 public:
  bool add(OrderId id, Side side, Price price, Qty qty) {
    if (qty == 0 || orders_.contains(id)) return false;
    orders_.emplace(id, Order{side, price, qty, next_seq_++});
    if (side == Side::Buy) {
      bids_[price] += qty;
    } else {
      asks_[price] += qty;
    }
    return true;
  }

  bool cancel(OrderId id, Qty qty) { return reduce(id, qty); }
  bool execute(OrderId id, Qty qty) { return reduce(id, qty); }

  bool remove(OrderId id) {
    const auto it = orders_.find(id);
    if (it == orders_.end()) return false;
    return reduce(id, it->second.qty);
  }

  bool replace(OrderId old_id, OrderId new_id, Price price, Qty qty) {
    const auto it = orders_.find(old_id);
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

  std::vector<Level> bids(std::size_t depth) const { return top(bids_, depth); }
  std::vector<Level> asks(std::size_t depth) const { return top(asks_, depth); }

  Qty qty_at(Side side, Price price) const {
    return side == Side::Buy ? lookup(bids_, price) : lookup(asks_, price);
  }

  // The line at one price, in arrival order (partial cancels keep their place).
  std::vector<QueuedOrder> queue_at(Side side, Price price) const {
    std::vector<std::pair<std::uint64_t, QueuedOrder>> tmp;
    for (const auto& [id, o] : orders_) {
      if (o.side == side && o.price == price) tmp.push_back({o.seq, QueuedOrder{id, o.qty}});
    }
    std::sort(tmp.begin(), tmp.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<QueuedOrder> out;
    out.reserve(tmp.size());
    for (const auto& t : tmp) out.push_back(t.second);
    return out;
  }

  std::optional<std::uint64_t> qty_ahead(OrderId id) const {
    const auto it = orders_.find(id);
    if (it == orders_.end()) return std::nullopt;
    std::uint64_t ahead = 0;
    for (const auto& [other_id, o] : orders_) {
      if (o.side == it->second.side && o.price == it->second.price && o.seq < it->second.seq) {
        ahead += o.qty;
      }
    }
    return ahead;
  }

  std::size_t order_count() const noexcept { return orders_.size(); }
  std::size_t bid_levels() const noexcept { return bids_.size(); }
  std::size_t ask_levels() const noexcept { return asks_.size(); }

 private:
  struct Order {
    Side side;
    Price price;
    Qty qty;
    std::uint64_t seq;
  };
  using BidMap = std::map<Price, Qty, std::greater<Price>>;
  using AskMap = std::map<Price, Qty>;

  bool reduce(OrderId id, Qty qty) {
    const auto it = orders_.find(id);
    if (it == orders_.end() || qty == 0 || qty > it->second.qty) return false;
    if (it->second.side == Side::Buy) {
      sub(bids_, it->second.price, qty);
    } else {
      sub(asks_, it->second.price, qty);
    }
    it->second.qty -= qty;
    if (it->second.qty == 0) orders_.erase(it);
    return true;
  }

  template <class Map>
  static void sub(Map& m, Price price, Qty qty) {
    const auto it = m.find(price);
    it->second -= qty;
    if (it->second == 0) m.erase(it);
  }

  template <class Map>
  static Qty lookup(const Map& m, Price price) {
    const auto it = m.find(price);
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
  std::uint64_t next_seq_ = 0;
};

}  // namespace tickline
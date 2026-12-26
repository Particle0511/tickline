#pragma once

// Passive limit order book for replaying a feed: applies events, does no matching.
// Each side is one contiguous vector of price levels with the BEST price at the back.
// Each level keeps its orders in a FIFO line (doubly linked nodes in a pool): new orders join
// the back, partial cancels/executions keep their place, deletes close the line, replaces
// go to the back. Orders are found through a flat hash table (OrderTable).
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
  struct OrderInfo {
    Side side;
    Price price;
    Qty qty;
  };

  // expected_orders: peak number of simultaneously open orders (pre-sizes the containers).
  explicit OrderBook(std::size_t expected_orders = 0) : orders_(expected_orders) {
    nodes_.reserve(expected_orders);
  }

  // Mutators return false and change nothing if the operation is invalid.
  bool add(OrderId id, Side side, Price price, Qty qty) {
    if (qty == 0 || id == OrderTable::kEmptyKey) return false;
    const std::uint32_t n = alloc_node(id, qty);
    if (!orders_.insert(id, side, price, n)) {
      free_node(n);
      return false;
    }
    Levels& v = levels(side);
    const auto lv = locate(v, side, price);
    if (lv != v.end() && lv->price == price) {
      nodes_[n].prev = lv->tail;
      nodes_[lv->tail].next = n;
      lv->tail = n;
      lv->qty += qty;
      ++lv->orders;
    } else {
      v.insert(lv, PriceLevel{price, qty, 1, n, n});
    }
    return true;
  }

  bool cancel(OrderId id, Qty qty) { return reduce(id, qty); }
  bool execute(OrderId id, Qty qty) { return reduce(id, qty); }

  bool remove(OrderId id) {
    Entry* e = orders_.find(id);
    if (e == nullptr) return false;
    return reduce_entry(e, nodes_[e->node].qty);
  }

  bool replace(OrderId old_id, OrderId new_id, Price price, Qty qty) {
    if (qty == 0 || new_id == OrderTable::kEmptyKey) return false;
    Entry* e = orders_.find(old_id);
    if (e == nullptr) return false;
    if (new_id != old_id && orders_.contains(new_id)) return false;
    const Side side = e->side;
    reduce_entry(e, nodes_[e->node].qty);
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

  // Side, price and remaining quantity of an open order (nullopt if the id is unknown).
  std::optional<OrderInfo> order_info(OrderId id) const {
    const Entry* e = orders_.find(id);
    if (e == nullptr) return std::nullopt;
    return OrderInfo{e->side, e->price, nodes_[e->node].qty};
  }

  // Shares queued ahead of this order at its price (nullopt if the id is unknown).
  std::optional<std::uint64_t> qty_ahead(OrderId id) const {
    const Entry* e = orders_.find(id);
    if (e == nullptr) return std::nullopt;
    const Levels& v = levels(e->side);
    const auto lv = locate(v, e->side, e->price);
    assert(lv != v.end() && lv->price == e->price);
    std::uint64_t ahead = 0;
    for (std::uint32_t n = lv->head; n != e->node; n = nodes_[n].next) ahead += nodes_[n].qty;
    return ahead;
  }

  // The line at one price, front first.
  std::vector<QueuedOrder> queue_at(Side side, Price price) const {
    std::vector<QueuedOrder> out;
    const Levels& v = levels(side);
    const auto lv = locate(v, side, price);
    if (lv == v.end() || lv->price != price) return out;
    for (std::uint32_t n = lv->head; n != kNil; n = nodes_[n].next) {
      out.push_back(QueuedOrder{nodes_[n].id, nodes_[n].qty});
    }
    return out;
  }

  // Audits every link, count and sum; for tests.
  bool check_invariants() const {
    std::size_t total = 0;
    for (const Side s : {Side::Buy, Side::Sell}) {
      const Levels& v = levels(s);
      for (std::size_t i = 0; i < v.size(); ++i) {
        const PriceLevel& l = v[i];
        if (i > 0) {
          const bool ordered = s == Side::Buy ? v[i - 1].price < l.price : v[i - 1].price > l.price;
          if (!ordered) return false;
        }
        std::uint64_t sum = 0;
        std::uint32_t count = 0;
        std::uint32_t prev = kNil;
        for (std::uint32_t n = l.head; n != kNil; n = nodes_[n].next) {
          if (nodes_[n].prev != prev || nodes_[n].qty == 0) return false;
          sum += nodes_[n].qty;
          ++count;
          prev = n;
          if (count > l.orders) return false;
        }
        if (count == 0 || count != l.orders || prev != l.tail || sum != l.qty) return false;
        total += count;
      }
    }
    return total == orders_.size();
  }

  std::size_t order_count() const noexcept { return orders_.size(); }
  std::size_t bid_levels() const noexcept { return bids_.size(); }
  std::size_t ask_levels() const noexcept { return asks_.size(); }

 private:
  using Entry = OrderTable::Entry;

  static constexpr std::uint32_t kNil = 0xFFFFFFFFU;

  struct Node {
    OrderId id;
    Qty qty;
    std::uint32_t prev;
    std::uint32_t next;
  };

  struct PriceLevel {
    Price price;
    Qty qty;
    std::uint32_t orders;
    std::uint32_t head;
    std::uint32_t tail;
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

  std::uint32_t alloc_node(OrderId id, Qty qty) {
    if (free_head_ != kNil) {
      const std::uint32_t n = free_head_;
      free_head_ = nodes_[n].next;
      nodes_[n] = Node{id, qty, kNil, kNil};
      return n;
    }
    assert(nodes_.size() < kNil);
    nodes_.push_back(Node{id, qty, kNil, kNil});
    return static_cast<std::uint32_t>(nodes_.size() - 1);
  }

  void free_node(std::uint32_t n) noexcept {
    nodes_[n].next = free_head_;
    free_head_ = n;
  }

  bool reduce(OrderId id, Qty qty) {
    Entry* e = orders_.find(id);
    if (e == nullptr || qty == 0 || qty > nodes_[e->node].qty) return false;
    return reduce_entry(e, qty);
  }

  // Precondition: 0 < qty <= the order's quantity. `e` is invalid afterwards.
  bool reduce_entry(Entry* e, Qty qty) {
    const Side side = e->side;
    const Price price = e->price;
    const std::uint32_t n = e->node;
    Levels& v = levels(side);
    const auto lv = locate(v, side, price);
    assert(lv != v.end() && lv->price == price);
    Node& nd = nodes_[n];
    lv->qty -= qty;
    nd.qty -= qty;
    if (nd.qty == 0) {
      if (nd.prev != kNil) {
        nodes_[nd.prev].next = nd.next;
      } else {
        lv->head = nd.next;
      }
      if (nd.next != kNil) {
        nodes_[nd.next].prev = nd.prev;
      } else {
        lv->tail = nd.prev;
      }
      --lv->orders;
      free_node(n);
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
  std::vector<Node> nodes_;
  std::uint32_t free_head_ = kNil;
  Levels bids_;
  Levels asks_;
};

}  // namespace tickline
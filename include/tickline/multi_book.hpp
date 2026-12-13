#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

#include "tickline/event.hpp"
#include "tickline/order_book.hpp"

namespace tickline {

// One OrderBook per stock locate, created on the first Add for that stock.
class MultiBook {
 public:
  MultiBook() : books_(65536) {}

  bool apply(std::uint16_t locate, const Event& e) {
    std::unique_ptr<OrderBook>& slot = books_[locate];
    if (!slot) {
      if (e.type != EventType::Add) {
        ++rejected_;
        return false;
      }
      slot = std::make_unique<OrderBook>();
    }
    const bool ok = apply_event(*slot, e);
    if (ok) {
      ++applied_;
    } else {
      ++rejected_;
    }
    return ok;
  }

  const OrderBook* book(std::uint16_t locate) const { return books_[locate].get(); }

  std::uint64_t applied() const noexcept { return applied_; }
  std::uint64_t rejected() const noexcept { return rejected_; }

  std::size_t open_orders() const {
    std::size_t n = 0;
    for (const auto& b : books_) {
      if (b) n += b->order_count();
    }
    return n;
  }

  // Sum of per-book digests, so disjoint shards can be combined by adding their checksums.
  std::uint64_t checksum() const {
    std::uint64_t total = 0;
    for (std::size_t i = 0; i < books_.size(); ++i) {
      if (books_[i]) total += digest(i, *books_[i]);
    }
    return total;
  }

 private:
  static std::uint64_t digest(std::size_t locate, const OrderBook& b) {
    std::uint64_t h = 1469598103934665603ULL;
    auto mix = [&h](std::uint64_t v) { h = (h ^ v) * 1099511628211ULL; };
    mix(locate);
    mix(b.order_count());
    mix(b.bid_levels());
    mix(b.ask_levels());
    if (const auto bid = b.best_bid()) {
      mix(bid->price);
      mix(bid->qty);
    }
    if (const auto ask = b.best_ask()) {
      mix(ask->price);
      mix(ask->qty);
    }
    return h;
  }

  std::vector<std::unique_ptr<OrderBook>> books_;
  std::uint64_t applied_ = 0;
  std::uint64_t rejected_ = 0;
};

}  // namespace tickline
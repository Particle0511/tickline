#pragma once

// Open-addressing hash table keyed by OrderId: linear probing, power-of-two capacity,
// Fibonacci hashing, backward-shift deletion (no tombstones), load factor <= 0.5.
// The payload is the order's side, price and the index of its queue node in the book.
// Pointers returned by find() are invalidated by insert() and erase().

#include <bit>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "tickline/types.hpp"

namespace tickline {

class OrderTable {
 public:
  struct Entry {
    OrderId key;
    Price price;
    std::uint32_t node;
    Side side;
  };

  // Reserved: this key marks an empty slot and can never be stored.
  static constexpr OrderId kEmptyKey = ~OrderId{0};

  explicit OrderTable(std::size_t expected = 0) {
    std::size_t cap = 16;
    while (cap < expected * 2) cap <<= 1;
    init(cap);
  }

  Entry* find(OrderId id) noexcept {
    std::size_t i = home(id);
    while (slots_[i].key != kEmptyKey) {
      if (slots_[i].key == id) return &slots_[i];
      i = (i + 1) & mask_;
    }
    return nullptr;
  }

  const Entry* find(OrderId id) const noexcept {
    std::size_t i = home(id);
    while (slots_[i].key != kEmptyKey) {
      if (slots_[i].key == id) return &slots_[i];
      i = (i + 1) & mask_;
    }
    return nullptr;
  }

  bool contains(OrderId id) const noexcept { return find(id) != nullptr; }

  // Returns false if the id already exists (or is the reserved key).
  bool insert(OrderId id, Side side, Price price, std::uint32_t node) {
    if (id == kEmptyKey) return false;
    if ((size_ + 1) * 2 > slots_.size()) grow();
    std::size_t i = home(id);
    while (slots_[i].key != kEmptyKey) {
      if (slots_[i].key == id) return false;
      i = (i + 1) & mask_;
    }
    slots_[i] = Entry{id, price, node, side};
    ++size_;
    return true;
  }

  void erase(Entry* e) noexcept {
    std::size_t i = static_cast<std::size_t>(e - slots_.data());
    std::size_t j = i;
    for (;;) {
      j = (j + 1) & mask_;
      if (slots_[j].key == kEmptyKey) break;
      const std::size_t k = home(slots_[j].key);
      const bool stays = (i <= j) ? (i < k && k <= j) : (i < k || k <= j);
      if (stays) continue;
      slots_[i] = slots_[j];
      i = j;
    }
    slots_[i].key = kEmptyKey;
    --size_;
  }

  std::size_t size() const noexcept { return size_; }
  std::size_t capacity() const noexcept { return slots_.size(); }

 private:
  static constexpr OrderId kHashMul = 0x9E3779B97F4A7C15ULL;

  void init(std::size_t cap) {
    slots_.assign(cap, Entry{kEmptyKey, 0, 0, Side::Buy});
    mask_ = cap - 1;
    shift_ = 64 - std::countr_zero(cap);
    size_ = 0;
  }

  std::size_t home(OrderId k) const noexcept {
    return static_cast<std::size_t>((k * kHashMul) >> shift_);
  }

  void grow() {
    std::vector<Entry> old = std::move(slots_);
    const std::size_t count = size_;
    init(old.size() * 2);
    for (const Entry& e : old) {
      if (e.key == kEmptyKey) continue;
      std::size_t i = home(e.key);
      while (slots_[i].key != kEmptyKey) i = (i + 1) & mask_;
      slots_[i] = e;
    }
    size_ = count;
  }

  std::vector<Entry> slots_;
  std::size_t mask_ = 0;
  int shift_ = 0;
  std::size_t size_ = 0;
};

}  // namespace tickline
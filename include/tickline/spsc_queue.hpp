#pragma once

// Bounded lock-free single-producer / single-consumer ring buffer.
// One thread calls try_push, one other thread calls try_pop.
// head/tail are free-running counters; slot = counter & mask.
// Each side publishes with a release store and reads the other side's counter with
// an acquire load, only when its cached copy says full/empty.

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstddef>
#include <memory>
#include <type_traits>

namespace tickline {

inline constexpr std::size_t kCacheLine = 64;

template <class T>
class SpscQueue {
  static_assert(std::is_trivially_copyable_v<T>, "T must be trivially copyable");

 public:
  explicit SpscQueue(std::size_t min_capacity)
      : capacity_(std::bit_ceil(std::max<std::size_t>(min_capacity, 2))),
        mask_(capacity_ - 1),
        buf_(std::make_unique<T[]>(capacity_)) {}

  SpscQueue(const SpscQueue&) = delete;
  SpscQueue& operator=(const SpscQueue&) = delete;

  std::size_t capacity() const noexcept { return capacity_; }

  bool try_push(const T& v) noexcept {
    const std::size_t t = tail_.load(std::memory_order_relaxed);
    if (t - cached_head_ == capacity_) {
      cached_head_ = head_.load(std::memory_order_acquire);
      if (t - cached_head_ == capacity_) return false;
    }
    buf_[t & mask_] = v;
    tail_.store(t + 1, std::memory_order_release);
    return true;
  }

  bool try_pop(T& out) noexcept {
    const std::size_t h = head_.load(std::memory_order_relaxed);
    if (h == cached_tail_) {
      cached_tail_ = tail_.load(std::memory_order_acquire);
      if (h == cached_tail_) return false;
    }
    out = buf_[h & mask_];
    head_.store(h + 1, std::memory_order_release);
    return true;
  }

 private:
  // Consumer-owned cache line.
  alignas(kCacheLine) std::atomic<std::size_t> head_{0};
  std::size_t cached_tail_ = 0;
  // Producer-owned cache line.
  alignas(kCacheLine) std::atomic<std::size_t> tail_{0};
  std::size_t cached_head_ = 0;
  // Read-only after construction.
  alignas(kCacheLine) const std::size_t capacity_;
  const std::size_t mask_;
  std::unique_ptr<T[]> buf_;
};

}  // namespace tickline
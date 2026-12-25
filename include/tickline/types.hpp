#pragma once

#include <cstdint>

namespace tickline {

// Prices are integers with 4 implied decimals (1234500 = $123.4500).
using Price = std::uint32_t;
using Qty = std::uint32_t;
using OrderId = std::uint64_t;
using Timestamp = std::uint64_t;  // ns since midnight

inline constexpr Price kPriceScale = 10'000;

enum class Side : std::uint8_t { Buy, Sell };

constexpr Side opposite(Side s) noexcept {
  return s == Side::Buy ? Side::Sell : Side::Buy;
}

constexpr double price_to_dollars(Price p) noexcept {
  return static_cast<double>(p) / static_cast<double>(kPriceScale);
}

struct Level {
  Price price{};
  Qty qty{};
  friend bool operator==(const Level&, const Level&) = default;
};

struct QueuedOrder {
  OrderId id{};
  Qty qty{};
  friend bool operator==(const QueuedOrder&, const QueuedOrder&) = default;
};

}  // namespace tickline
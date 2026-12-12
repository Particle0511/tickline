#pragma once

#include <cstdint>

namespace tickline {

// ITCH prices are unsigned integers with 4 implied decimal places
using Price = std::uint32_t;
using Qty = std::uint32_t;
using OrderId = std::uint64_t;
using Timestamp = std::uint64_t;  

inline constexpr Price kPriceScale = 10'000;

enum class Side : std::uint8_t { Buy, Sell };

constexpr Side opposite(Side s) noexcept {
  return s == Side::Buy ? Side::Sell : Side::Buy;
}

constexpr double price_to_dollars(Price p) noexcept {
  return static_cast<double>(p) / static_cast<double>(kPriceScale);
}

}  
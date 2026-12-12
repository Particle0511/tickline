#include <gtest/gtest.h>

#include "tickline/types.hpp"

using namespace tickline;

TEST(Types, OppositeSide) {
  EXPECT_EQ(opposite(Side::Buy), Side::Sell);
  EXPECT_EQ(opposite(Side::Sell), Side::Buy);
}

TEST(Types, PriceToDollars) {
  EXPECT_DOUBLE_EQ(price_to_dollars(1'234'500), 123.45);
  EXPECT_DOUBLE_EQ(price_to_dollars(0), 0.0);
}

TEST(Types, ConstexprUsable) {
  static_assert(opposite(Side::Buy) == Side::Sell);
  static_assert(kPriceScale == 10'000);
}
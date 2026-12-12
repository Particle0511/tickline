#include <gtest/gtest.h>

#include <ostream>

#include "reference_book.hpp"

namespace tickline {
// Nicer failure messages.
void PrintTo(const Level& l, std::ostream* os) { *os << "{price=" << l.price << ", qty=" << l.qty << "}"; }
}  // namespace tickline

using namespace tickline;

TEST(ReferenceBook, StartsEmpty) {
  ReferenceBook b;
  EXPECT_FALSE(b.best_bid().has_value());
  EXPECT_FALSE(b.best_ask().has_value());
  EXPECT_EQ(b.order_count(), 0u);
}

TEST(ReferenceBook, BestPricesAreCorrect) {
  ReferenceBook b;
  EXPECT_TRUE(b.add(1, Side::Buy, 100, 10));
  EXPECT_TRUE(b.add(2, Side::Buy, 101, 5));
  EXPECT_TRUE(b.add(3, Side::Sell, 103, 7));
  EXPECT_TRUE(b.add(4, Side::Sell, 102, 4));
  EXPECT_EQ(b.best_bid(), (Level{101, 5}));
  EXPECT_EQ(b.best_ask(), (Level{102, 4}));
}

TEST(ReferenceBook, OrdersAtSamePriceAggregate) {
  ReferenceBook b;
  b.add(1, Side::Buy, 100, 10);
  b.add(2, Side::Buy, 100, 15);
  EXPECT_EQ(b.best_bid(), (Level{100, 25}));
  EXPECT_EQ(b.bid_levels(), 1u);
  EXPECT_EQ(b.order_count(), 2u);
}

TEST(ReferenceBook, PartialCancelAndExecuteReduceQty) {
  ReferenceBook b;
  b.add(1, Side::Sell, 200, 10);
  EXPECT_TRUE(b.cancel(1, 3));
  EXPECT_EQ(b.best_ask(), (Level{200, 7}));
  EXPECT_TRUE(b.execute(1, 7));  // fully filled -> order and level disappear
  EXPECT_FALSE(b.best_ask().has_value());
  EXPECT_EQ(b.order_count(), 0u);
}

TEST(ReferenceBook, RemoveDeletesOrderAndEmptyLevel) {
  ReferenceBook b;
  b.add(1, Side::Buy, 100, 10);
  b.add(2, Side::Buy, 99, 5);
  EXPECT_TRUE(b.remove(1));
  EXPECT_EQ(b.best_bid(), (Level{99, 5}));
  EXPECT_EQ(b.bid_levels(), 1u);
}

TEST(ReferenceBook, ReplaceMovesOrder) {
  ReferenceBook b;
  b.add(1, Side::Buy, 100, 10);
  EXPECT_TRUE(b.replace(1, 2, 105, 20));
  EXPECT_EQ(b.best_bid(), (Level{105, 20}));
  EXPECT_EQ(b.qty_at(Side::Buy, 100), 0u);
  EXPECT_FALSE(b.remove(1));  // old id is gone
  EXPECT_TRUE(b.remove(2));
}

TEST(ReferenceBook, RejectsInvalidOperations) {
  ReferenceBook b;
  EXPECT_FALSE(b.add(1, Side::Buy, 100, 0));  // zero qty
  EXPECT_TRUE(b.add(1, Side::Buy, 100, 10));
  EXPECT_FALSE(b.add(1, Side::Sell, 101, 5));  // duplicate id
  EXPECT_FALSE(b.cancel(99, 1));               // unknown id
  EXPECT_FALSE(b.cancel(1, 11));               // more than resting
  EXPECT_FALSE(b.cancel(1, 0));                // zero qty
  EXPECT_FALSE(b.remove(99));
  EXPECT_FALSE(b.replace(99, 5, 100, 1));
  EXPECT_EQ(b.best_bid(), (Level{100, 10}));   // book unchanged by failures
}

TEST(ReferenceBook, DepthIsOrderedBestFirst) {
  ReferenceBook b;
  b.add(1, Side::Buy, 98, 1);
  b.add(2, Side::Buy, 100, 2);
  b.add(3, Side::Buy, 99, 3);
  b.add(4, Side::Sell, 103, 4);
  b.add(5, Side::Sell, 101, 5);
  const std::vector<Level> expected_bids{{100, 2}, {99, 3}};
  const std::vector<Level> expected_asks{{101, 5}, {103, 4}};
  EXPECT_EQ(b.bids(2), expected_bids);
  EXPECT_EQ(b.asks(5), expected_asks);
}
#include <gtest/gtest.h>

#include "test_utils.hpp"
#include "tickline/multi_book.hpp"

using namespace tickline;

namespace {

Event make_add(OrderId id, Side s, Price p, Qty q) {
  return Event{id, 0, p, q, EventType::Add, s};
}

}  // namespace

TEST(MultiBook, RoutesByLocate) {
  MultiBook mb;
  EXPECT_TRUE(mb.apply(1, make_add(1, Side::Buy, 100, 10)));
  EXPECT_TRUE(mb.apply(2, make_add(1, Side::Sell, 200, 5)));
  ASSERT_NE(mb.book(1), nullptr);
  ASSERT_NE(mb.book(2), nullptr);
  EXPECT_EQ(mb.book(1)->best_bid(), (Level{100, 10}));
  EXPECT_FALSE(mb.book(1)->best_ask().has_value());
  EXPECT_EQ(mb.book(2)->best_ask(), (Level{200, 5}));
  EXPECT_TRUE(mb.book(3) == nullptr);
  EXPECT_EQ(mb.open_orders(), 2u);
  EXPECT_EQ(mb.applied(), 2u);
}

TEST(MultiBook, NonAddForUnknownStockIsRejected) {
  MultiBook mb;
  const Event del{5, 0, 0, 0, EventType::Delete, Side::Buy};
  EXPECT_FALSE(mb.apply(9, del));
  EXPECT_EQ(mb.rejected(), 1u);
  EXPECT_TRUE(mb.book(9) == nullptr);
}

TEST(MultiBook, ChecksumIsDeterministicAndSensitive) {
  MultiBook a, b;
  for (MultiBook* m : {&a, &b}) {
    m->apply(1, make_add(1, Side::Buy, 100, 10));
    m->apply(1, make_add(2, Side::Sell, 105, 7));
    m->apply(4, make_add(3, Side::Buy, 50, 1));
  }
  EXPECT_EQ(a.checksum(), b.checksum());
  b.apply(4, make_add(4, Side::Buy, 50, 1));
  EXPECT_NE(a.checksum(), b.checksum());
}

TEST(MultiBook, ChecksumIsAdditiveAcrossDisjointShards) {
  MultiBook all, shard_a, shard_b;
  all.apply(1, make_add(1, Side::Buy, 100, 10));
  shard_a.apply(1, make_add(1, Side::Buy, 100, 10));
  all.apply(2, make_add(1, Side::Sell, 200, 5));
  shard_b.apply(2, make_add(1, Side::Sell, 200, 5));
  all.apply(1, make_add(2, Side::Sell, 105, 7));
  shard_a.apply(1, make_add(2, Side::Sell, 105, 7));
  EXPECT_EQ(all.checksum(), shard_a.checksum() + shard_b.checksum());
}
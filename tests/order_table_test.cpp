#include <gtest/gtest.h>

#include <cstdint>
#include <random>
#include <unordered_map>

#include "tickline/order_table.hpp"

using namespace tickline;

TEST(OrderTable, InsertFindErase) {
  OrderTable t;
  EXPECT_TRUE(t.insert(5, Side::Sell, 100, 7));
  OrderTable::Entry* e = t.find(5);
  ASSERT_NE(e, nullptr);
  EXPECT_EQ(e->price, 100u);
  EXPECT_EQ(e->node, 7u);
  EXPECT_EQ(e->side, Side::Sell);
  EXPECT_EQ(t.size(), 1u);
  t.erase(e);
  EXPECT_EQ(t.find(5), nullptr);
  EXPECT_EQ(t.size(), 0u);
}

TEST(OrderTable, RejectsDuplicateAndReservedKey) {
  OrderTable t;
  EXPECT_TRUE(t.insert(1, Side::Buy, 10, 1));
  EXPECT_FALSE(t.insert(1, Side::Sell, 20, 2));
  EXPECT_FALSE(t.insert(OrderTable::kEmptyKey, Side::Buy, 10, 1));
  EXPECT_EQ(t.find(1)->price, 10u);
  EXPECT_EQ(t.size(), 1u);
}

TEST(OrderTable, GrowsAndKeepsEntries) {
  OrderTable t;
  for (OrderId k = 1; k <= 20000; ++k) {
    ASSERT_TRUE(t.insert(k, Side::Buy, static_cast<Price>(k), static_cast<std::uint32_t>(k % 100 + 1)));
  }
  EXPECT_EQ(t.size(), 20000u);
  for (OrderId k = 1; k <= 20000; ++k) {
    const OrderTable::Entry* e = t.find(k);
    ASSERT_NE(e, nullptr);
    ASSERT_EQ(e->price, static_cast<Price>(k));
  }
  EXPECT_EQ(t.find(20001), nullptr);
}

namespace {

struct Val {
  Price price;
  std::uint32_t node;
  Side side;
};

void check_all(const OrderTable& t, const std::unordered_map<OrderId, Val>& ref,
               std::uint64_t keyspace, std::uint64_t seed, int step) {
  ASSERT_EQ(t.size(), ref.size()) << "seed=" << seed << " step=" << step;
  for (OrderId k = 1; k <= keyspace; ++k) {
    const OrderTable::Entry* e = t.find(k);
    const auto it = ref.find(k);
    ASSERT_EQ(e != nullptr, it != ref.end()) << "key=" << k << " seed=" << seed << " step=" << step;
    if (e != nullptr) {
      ASSERT_EQ(e->price, it->second.price) << "key=" << k;
      ASSERT_EQ(e->node, it->second.node) << "key=" << k;
      ASSERT_EQ(e->side, it->second.side) << "key=" << k;
    }
  }
}

void run_fuzz(std::uint64_t seed, int ops, std::uint64_t keyspace, int full_every) {
  std::mt19937_64 rng(seed);
  auto rnd = [&rng](std::uint64_t lo, std::uint64_t hi) {
    return std::uniform_int_distribution<std::uint64_t>(lo, hi)(rng);
  };
  OrderTable table;
  std::unordered_map<OrderId, Val> ref;
  for (int i = 0; i < ops; ++i) {
    const OrderId key = rnd(1, keyspace);
    if (rnd(0, 99) < 55) {
      const Val v{static_cast<Price>(rnd(1, 1'000'000)), static_cast<std::uint32_t>(rnd(0, 500)),
                  rnd(0, 1) == 0 ? Side::Buy : Side::Sell};
      const bool expected = ref.emplace(key, v).second;
      ASSERT_EQ(table.insert(key, v.side, v.price, v.node), expected)
          << "insert key=" << key << " seed=" << seed << " step=" << i;
    } else {
      const auto it = ref.find(key);
      OrderTable::Entry* e = table.find(key);
      ASSERT_EQ(e != nullptr, it != ref.end())
          << "find key=" << key << " seed=" << seed << " step=" << i;
      if (e != nullptr) {
        table.erase(e);
        ref.erase(it);
      }
    }
    if (i % full_every == 0) {
      ASSERT_NO_FATAL_FAILURE(check_all(table, ref, keyspace, seed, i));
    }
  }
  ASSERT_NO_FATAL_FAILURE(check_all(table, ref, keyspace, seed, ops));
}

}  // namespace

TEST(OrderTableFuzz, TinyKeyspaceForcesCollisionsAndWraparound) {
  for (std::uint64_t seed : {1ULL, 2ULL, 3ULL, 99ULL}) run_fuzz(seed, 50000, 24, 1);
}

TEST(OrderTableFuzz, MediumKeyspace) { run_fuzz(5, 100000, 300, 7); }

TEST(OrderTableFuzz, LargeKeyspaceWithGrowth) { run_fuzz(11, 150000, 5000, 211); }
#include <gtest/gtest.h>

#include <cstdint>
#include <limits>
#include <optional>
#include <random>
#include <vector>

#include "reference_book.hpp"
#include "test_utils.hpp"
#include "tickline/order_book.hpp"

using namespace tickline;

namespace {
using Queue = std::vector<QueuedOrder>;
using Ahead = std::optional<std::uint64_t>;
}  // namespace

TEST(OrderBook, StartsEmpty) {
  OrderBook b;
  EXPECT_FALSE(b.best_bid().has_value());
  EXPECT_FALSE(b.best_ask().has_value());
  EXPECT_EQ(b.order_count(), 0u);
  EXPECT_TRUE(b.check_invariants());
}

TEST(OrderBook, BestPricesAndAggregation) {
  OrderBook b;
  b.add(1, Side::Buy, 100, 10);
  b.add(2, Side::Buy, 101, 5);
  b.add(3, Side::Buy, 101, 6);
  b.add(4, Side::Sell, 103, 7);
  b.add(5, Side::Sell, 102, 4);
  EXPECT_EQ(b.best_bid(), (Level{101, 11}));
  EXPECT_EQ(b.best_ask(), (Level{102, 4}));
  EXPECT_EQ(b.bid_levels(), 2u);
}

TEST(OrderBook, ExecuteRemovesEmptyLevel) {
  OrderBook b;
  b.add(1, Side::Sell, 200, 10);
  EXPECT_TRUE(b.execute(1, 4));
  EXPECT_EQ(b.best_ask(), (Level{200, 6}));
  EXPECT_TRUE(b.execute(1, 6));
  EXPECT_FALSE(b.best_ask().has_value());
  EXPECT_EQ(b.order_count(), 0u);
}

TEST(OrderBook, ReplaceMovesOrder) {
  OrderBook b;
  b.add(1, Side::Buy, 100, 10);
  EXPECT_TRUE(b.replace(1, 2, 105, 20));
  EXPECT_EQ(b.best_bid(), (Level{105, 20}));
  EXPECT_EQ(b.qty_at(Side::Buy, 100), 0u);
  EXPECT_FALSE(b.remove(1));
}

TEST(OrderBook, RejectsInvalidOperations) {
  OrderBook b;
  EXPECT_FALSE(b.add(1, Side::Buy, 100, 0));
  EXPECT_TRUE(b.add(1, Side::Buy, 100, 10));
  EXPECT_FALSE(b.add(1, Side::Sell, 101, 5));
  EXPECT_FALSE(b.add(OrderTable::kEmptyKey, Side::Buy, 100, 5));
  EXPECT_FALSE(b.cancel(99, 1));
  EXPECT_FALSE(b.cancel(1, 11));
  EXPECT_FALSE(b.cancel(1, 0));
  EXPECT_FALSE(b.remove(99));
  EXPECT_FALSE(b.replace(1, OrderTable::kEmptyKey, 100, 5));
  EXPECT_EQ(b.best_bid(), (Level{100, 10}));
  EXPECT_TRUE(b.check_invariants());
}

TEST(OrderBookQueue, FifoOrderAndQtyAhead) {
  OrderBook b;
  b.add(1, Side::Buy, 100, 10);
  b.add(2, Side::Buy, 100, 20);
  b.add(3, Side::Buy, 100, 30);
  const Queue expected{{1, 10}, {2, 20}, {3, 30}};
  EXPECT_EQ(b.queue_at(Side::Buy, 100), expected);
  EXPECT_EQ(b.qty_ahead(1), Ahead{0});
  EXPECT_EQ(b.qty_ahead(2), Ahead{10});
  EXPECT_EQ(b.qty_ahead(3), Ahead{30});
  EXPECT_EQ(b.qty_ahead(99), std::nullopt);
  EXPECT_TRUE(b.check_invariants());
}

TEST(OrderBookQueue, PartialCancelKeepsPosition) {
  OrderBook b;
  b.add(1, Side::Sell, 200, 10);
  b.add(2, Side::Sell, 200, 20);
  b.add(3, Side::Sell, 200, 30);
  EXPECT_TRUE(b.cancel(2, 5));
  const Queue expected{{1, 10}, {2, 15}, {3, 30}};
  EXPECT_EQ(b.queue_at(Side::Sell, 200), expected);
  EXPECT_EQ(b.qty_ahead(3), Ahead{25});
  EXPECT_TRUE(b.check_invariants());
}

TEST(OrderBookQueue, ExecutingTheFrontAdvancesTheLine) {
  OrderBook b;
  b.add(1, Side::Buy, 100, 10);
  b.add(2, Side::Buy, 100, 20);
  b.add(3, Side::Buy, 100, 30);
  EXPECT_TRUE(b.execute(1, 10));
  const Queue expected{{2, 20}, {3, 30}};
  EXPECT_EQ(b.queue_at(Side::Buy, 100), expected);
  EXPECT_EQ(b.qty_ahead(2), Ahead{0});
  EXPECT_EQ(b.qty_ahead(3), Ahead{20});
  EXPECT_TRUE(b.check_invariants());
}

TEST(OrderBookQueue, RemovingTheMiddleClosesTheLine) {
  OrderBook b;
  b.add(1, Side::Buy, 100, 10);
  b.add(2, Side::Buy, 100, 20);
  b.add(3, Side::Buy, 100, 30);
  EXPECT_TRUE(b.remove(2));
  const Queue expected{{1, 10}, {3, 30}};
  EXPECT_EQ(b.queue_at(Side::Buy, 100), expected);
  EXPECT_EQ(b.qty_ahead(3), Ahead{10});
  EXPECT_TRUE(b.remove(3));
  EXPECT_TRUE(b.remove(1));
  EXPECT_TRUE(b.queue_at(Side::Buy, 100).empty());
  EXPECT_EQ(b.bid_levels(), 0u);
  EXPECT_TRUE(b.check_invariants());
}

TEST(OrderBookQueue, ReplaceGoesToTheBack) {
  OrderBook b;
  b.add(1, Side::Buy, 100, 10);
  b.add(2, Side::Buy, 100, 20);
  b.add(3, Side::Buy, 100, 30);
  EXPECT_TRUE(b.replace(1, 4, 100, 10));
  const Queue expected{{2, 20}, {3, 30}, {4, 10}};
  EXPECT_EQ(b.queue_at(Side::Buy, 100), expected);
  EXPECT_EQ(b.qty_ahead(4), Ahead{50});
  EXPECT_TRUE(b.check_invariants());
}

TEST(OrderBookQueue, PricesAndSidesHaveSeparateLines) {
  OrderBook b;
  b.add(1, Side::Buy, 100, 10);
  b.add(2, Side::Buy, 99, 20);
  b.add(3, Side::Sell, 100, 30);
  EXPECT_EQ(b.qty_ahead(2), Ahead{0});
  EXPECT_EQ(b.qty_ahead(3), Ahead{0});
  EXPECT_EQ(b.queue_at(Side::Buy, 100).size(), 1u);
  EXPECT_EQ(b.queue_at(Side::Sell, 100).size(), 1u);
  EXPECT_TRUE(b.check_invariants());
}

TEST(OrderBookQueue, NodeSlotsAreReused) {
  OrderBook b;
  for (OrderId i = 1; i <= 1000; ++i) {
    ASSERT_TRUE(b.add(i, Side::Buy, 100, 5));
    ASSERT_TRUE(b.remove(i));
  }
  b.add(5000, Side::Buy, 100, 7);
  b.add(5001, Side::Buy, 100, 8);
  const Queue expected{{5000, 7}, {5001, 8}};
  EXPECT_EQ(b.queue_at(Side::Buy, 100), expected);
  EXPECT_TRUE(b.check_invariants());
}

// Differential fuzz test: the fast book must match the reference after every operation,
// including queue order and shares ahead.
namespace {

constexpr std::size_t kAll = std::numeric_limits<std::size_t>::max();

void check_basic(const ReferenceBook& ref, const OrderBook& fast, std::uint64_t seed, int step) {
  ASSERT_EQ(ref.best_bid(), fast.best_bid()) << "seed=" << seed << " step=" << step;
  ASSERT_EQ(ref.best_ask(), fast.best_ask()) << "seed=" << seed << " step=" << step;
  ASSERT_EQ(ref.order_count(), fast.order_count()) << "seed=" << seed << " step=" << step;
  ASSERT_EQ(ref.bid_levels(), fast.bid_levels()) << "seed=" << seed << " step=" << step;
  ASSERT_EQ(ref.ask_levels(), fast.ask_levels()) << "seed=" << seed << " step=" << step;
}

void check_light(const ReferenceBook& ref, const OrderBook& fast, OrderId probe,
                 std::uint64_t seed, int step) {
  if (const auto b = ref.best_bid()) {
    ASSERT_EQ(ref.queue_at(Side::Buy, b->price), fast.queue_at(Side::Buy, b->price))
        << "seed=" << seed << " step=" << step;
  }
  if (const auto a = ref.best_ask()) {
    ASSERT_EQ(ref.queue_at(Side::Sell, a->price), fast.queue_at(Side::Sell, a->price))
        << "seed=" << seed << " step=" << step;
  }
  ASSERT_EQ(ref.qty_ahead(probe), fast.qty_ahead(probe))
      << "probe=" << probe << " seed=" << seed << " step=" << step;
  ASSERT_TRUE(fast.check_invariants()) << "seed=" << seed << " step=" << step;
}

void check_deep(const ReferenceBook& ref, const OrderBook& fast, std::uint64_t seed, int step) {
  ASSERT_EQ(ref.bids(kAll), fast.bids(kAll)) << "seed=" << seed << " step=" << step;
  ASSERT_EQ(ref.asks(kAll), fast.asks(kAll)) << "seed=" << seed << " step=" << step;
  for (const Side s : {Side::Buy, Side::Sell}) {
    const std::vector<Level> lvls = s == Side::Buy ? ref.bids(kAll) : ref.asks(kAll);
    for (const Level& l : lvls) {
      ASSERT_EQ(ref.queue_at(s, l.price), fast.queue_at(s, l.price))
          << "price=" << l.price << " seed=" << seed << " step=" << step;
    }
  }
}

void run_fuzz(std::uint64_t seed, int ops, Price price_lo, Price price_hi, int deep_every,
              int light_every) {
  std::mt19937_64 rng(seed);
  auto rnd = [&rng](std::uint64_t lo, std::uint64_t hi) {
    return std::uniform_int_distribution<std::uint64_t>(lo, hi)(rng);
  };

  ReferenceBook ref;
  OrderBook fast;
  std::vector<OrderId> live;
  OrderId next_id = 1;

  // Mostly real ids, sometimes bogus or stale ones.
  auto pick_id = [&]() -> OrderId {
    if (live.empty() || rnd(0, 19) == 0) return rnd(1, next_id + 5);
    return live[rnd(0, live.size() - 1)];
  };
  auto pick_price = [&]() { return static_cast<Price>(price_lo + rnd(0, price_hi - price_lo)); };
  auto pick_side = [&]() { return rnd(0, 1) == 0 ? Side::Buy : Side::Sell; };

  for (int i = 0; i < ops; ++i) {
    const std::uint64_t r = rnd(0, 99);
    if (r < 45) {
      const OrderId id = next_id++;
      const Side s = pick_side();
      const Price p = pick_price();
      const Qty q = static_cast<Qty>(1 + rnd(0, 99));
      const bool a = ref.add(id, s, p, q);
      const bool b = fast.add(id, s, p, q);
      ASSERT_EQ(a, b) << "add seed=" << seed << " step=" << i;
      if (a) live.push_back(id);
    } else if (r < 60) {
      const OrderId id = pick_id();
      const Qty q = static_cast<Qty>(1 + rnd(0, 120));
      ASSERT_EQ(ref.cancel(id, q), fast.cancel(id, q)) << "cancel seed=" << seed << " step=" << i;
    } else if (r < 75) {
      const OrderId id = pick_id();
      const Qty q = static_cast<Qty>(1 + rnd(0, 120));
      ASSERT_EQ(ref.execute(id, q), fast.execute(id, q))
          << "execute seed=" << seed << " step=" << i;
    } else if (r < 85) {
      const OrderId id = pick_id();
      ASSERT_EQ(ref.remove(id), fast.remove(id)) << "remove seed=" << seed << " step=" << i;
    } else if (r < 95) {
      const OrderId old_id = pick_id();
      OrderId new_id = next_id;
      bool fresh = true;
      if (rnd(0, 9) == 0) {
        new_id = pick_id();  // may collide with an existing id
        fresh = false;
      } else {
        ++next_id;
      }
      const Price p = pick_price();
      const Qty q = static_cast<Qty>(rnd(0, 100));  // 0 is invalid
      const bool a = ref.replace(old_id, new_id, p, q);
      const bool b = fast.replace(old_id, new_id, p, q);
      ASSERT_EQ(a, b) << "replace seed=" << seed << " step=" << i;
      if (a && fresh) live.push_back(new_id);
    } else {  // likely-invalid add: duplicate id or zero qty
      const OrderId id = pick_id();
      const Side s = pick_side();
      const Price p = pick_price();
      const Qty q = static_cast<Qty>(rnd(0, 1));
      const bool a = ref.add(id, s, p, q);
      const bool b = fast.add(id, s, p, q);
      ASSERT_EQ(a, b) << "bad-add seed=" << seed << " step=" << i;
    }
    ASSERT_NO_FATAL_FAILURE(check_basic(ref, fast, seed, i));
    if (i % light_every == 0) {
      ASSERT_NO_FATAL_FAILURE(check_light(ref, fast, pick_id(), seed, i));
    }
    if (i % deep_every == 0) {
      ASSERT_NO_FATAL_FAILURE(check_deep(ref, fast, seed, i));
    }
  }
  ASSERT_NO_FATAL_FAILURE(check_deep(ref, fast, seed, ops));
  ASSERT_NO_FATAL_FAILURE(check_light(ref, fast, pick_id(), seed, ops));
}

}  // namespace

TEST(OrderBookFuzz, NarrowPriceRangeForcesCollisions) {
  for (std::uint64_t seed : {1ULL, 2ULL, 3ULL, 42ULL, 2026ULL}) {
    run_fuzz(seed, 20000, 1000, 1020, 200, 4);
  }
}

TEST(OrderBookFuzz, WidePriceRange) { run_fuzz(7, 60000, 1000, 6000, 3000, 16); }
#include <gtest/gtest.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <random>
#include <thread>

#include "tickline/spsc_queue.hpp"

using namespace tickline;

TEST(SpscQueue, CapacityRoundsUpToPowerOfTwo) {
  EXPECT_EQ(SpscQueue<int>(5).capacity(), 8u);
  EXPECT_EQ(SpscQueue<int>(8).capacity(), 8u);
  EXPECT_EQ(SpscQueue<int>(0).capacity(), 2u);
}

TEST(SpscQueue, FifoOrderAndFullEmpty) {
  SpscQueue<int> q(4);
  int out = -1;
  EXPECT_FALSE(q.try_pop(out));
  for (int i = 0; i < 4; ++i) EXPECT_TRUE(q.try_push(i));
  EXPECT_FALSE(q.try_push(99));
  for (int i = 0; i < 4; ++i) {
    ASSERT_TRUE(q.try_pop(out));
    EXPECT_EQ(out, i);
  }
  EXPECT_FALSE(q.try_pop(out));
}

// Single-threaded random push/pop checked against std::deque; capacity 8 forces
// constant wraparound and full/empty edges.
TEST(SpscQueue, MatchesDequeModelSingleThreaded) {
  SpscQueue<int> q(8);
  std::deque<int> model;
  std::mt19937 rng(123);
  int next = 0;
  for (int i = 0; i < 200000; ++i) {
    if (rng() % 2 == 0) {
      const bool pushed = q.try_push(next);
      ASSERT_EQ(pushed, model.size() < q.capacity());
      if (pushed) model.push_back(next++);
    } else {
      int out = -1;
      const bool popped = q.try_pop(out);
      ASSERT_EQ(popped, !model.empty());
      if (popped) {
        ASSERT_EQ(out, model.front());
        model.pop_front();
      }
    }
  }
}

namespace {

struct Item {
  std::uint64_t seq;
  std::uint64_t inv;  // always ~seq; a mismatch means a torn or stale read
};

void run_stress(std::size_t capacity, std::uint64_t n) {
  SpscQueue<Item> q(capacity);
  std::atomic<bool> stop{false};
  std::thread producer([&] {
    for (std::uint64_t i = 0; i < n; ++i) {
      const Item item{i, ~i};
      while (!q.try_push(item)) {
        if (stop.load(std::memory_order_relaxed)) return;
        std::this_thread::yield();
      }
    }
  });

  std::uint64_t expected = 0;
  bool ok = true;
  Item got{};
  while (expected < n) {
    if (!q.try_pop(got)) {
      std::this_thread::yield();
      continue;
    }
    if (got.seq != expected || got.inv != ~expected) {
      ok = false;
      break;
    }
    ++expected;
  }
  stop.store(true, std::memory_order_relaxed);
  producer.join();
  EXPECT_TRUE(ok);
  EXPECT_EQ(expected, n);
}

}  // namespace

TEST(SpscQueueThreads, SmallQueueHammersFullAndEmpty) { run_stress(2, 300000); }

TEST(SpscQueueThreads, MediumQueue) { run_stress(1024, 1000000); }
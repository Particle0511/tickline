#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <random>
#include <vector>

#include "tickline/event.hpp"
#include "tickline/fill_simulator.hpp"
#include "tickline/order_book.hpp"

using namespace tickline;

namespace {

constexpr Price kP = 1'000'000;  // $100.00
constexpr Price kTick = 100;     // $0.01

Event add_ev(OrderId id, Side s, Price p, Qty q) { return Event{id, 0, p, q, EventType::Add, s}; }
Event exec_ev(OrderId id, Qty q) { return Event{id, 0, 0, q, EventType::Execute, Side::Buy}; }
Event cancel_ev(OrderId id, Qty q) { return Event{id, 0, 0, q, EventType::Cancel, Side::Buy}; }
Event del_ev(OrderId id) { return Event{id, 0, 0, 0, EventType::Delete, Side::Buy}; }
Event repl_ev(OrderId old_id, OrderId new_id, Price p, Qty q) {
  return Event{old_id, new_id, p, q, EventType::Replace, Side::Buy};
}

struct Rig {
  OrderBook book;
  FillSimulator sim;
  explicit Rig(SimConfig c = SimConfig{10, 0.0}) : sim(c) {}
  void step(const Event& ev, Timestamp ts) {
    sim.on_event(book, ev, ts);
    EXPECT_TRUE(apply_event(book, ev)) << "event rejected by the book at ts=" << ts;
  }
};

}  // namespace

TEST(OrderInfo, ReportsSidePriceAndRemainingQty) {
  OrderBook b;
  b.add(1, Side::Buy, 100, 50);
  b.add(2, Side::Sell, 200, 30);
  b.cancel(1, 20);
  const auto i1 = b.order_info(1);
  ASSERT_TRUE(i1.has_value());
  EXPECT_EQ(i1->side, Side::Buy);
  EXPECT_EQ(i1->price, 100u);
  EXPECT_EQ(i1->qty, 30u);
  EXPECT_EQ(b.order_info(2)->side, Side::Sell);
  EXPECT_FALSE(b.order_info(99).has_value());
  b.remove(1);
  EXPECT_FALSE(b.order_info(1).has_value());
}

TEST(FillSimulator, QueueAdvancesThenBehindOrdersFillUs) {
  Rig r;
  r.step(add_ev(1, Side::Buy, kP, 500), 1);
  r.step(add_ev(2, Side::Buy, kP, 300), 2);
  const std::uint64_t id = r.sim.submit(Side::Buy, kP, 200, 5);  // arrives at 15
  r.step(add_ev(9, Side::Sell, kP + 1000, 100), 10);
  EXPECT_EQ(r.sim.order(id).state, OrderState::Sent);

  r.step(add_ev(3, Side::Buy, kP - kTick, 50), 20);
  EXPECT_EQ(r.sim.order(id).state, OrderState::Working);
  EXPECT_EQ(r.sim.order(id).ahead, 800u);
  EXPECT_EQ(r.sim.order(id).initial_ahead, 800u);
  EXPECT_EQ(r.sim.order(id).arrive_ts, 15u);

  r.step(exec_ev(1, 500), 30);
  EXPECT_EQ(r.sim.order(id).ahead, 300u);
  r.step(exec_ev(2, 300), 31);
  EXPECT_EQ(r.sim.order(id).ahead, 0u);
  EXPECT_EQ(r.sim.order(id).state, OrderState::Working);

  r.step(add_ev(4, Side::Buy, kP, 400), 32);  // joins behind us
  r.step(exec_ev(4, 150), 33);
  EXPECT_EQ(r.sim.order(id).state, OrderState::PartiallyFilled);
  EXPECT_EQ(r.sim.order(id).remaining, 50u);
  EXPECT_EQ(r.sim.position(), 150);

  r.step(exec_ev(4, 250), 34);
  EXPECT_EQ(r.sim.order(id).state, OrderState::Filled);
  EXPECT_EQ(r.sim.order(id).remaining, 0u);
  EXPECT_EQ(r.sim.order(id).done_ts, 34u);
  EXPECT_EQ(r.sim.position(), 200);
  EXPECT_NEAR(r.sim.cash(), -20000.0, 1e-6);
  ASSERT_EQ(r.sim.fills().size(), 2u);
  EXPECT_EQ(r.sim.fills()[0].qty, 150u);
  EXPECT_EQ(r.sim.fills()[1].qty, 50u);
  EXPECT_FALSE(r.sim.fills()[0].trade_through);
  EXPECT_EQ(r.sim.fifo_violations(), 0u);
}

TEST(FillSimulator, CancelsDeletesAndReplacesAheadMoveUsForward) {
  Rig r;
  r.step(add_ev(1, Side::Buy, kP, 500), 1);
  r.step(add_ev(2, Side::Buy, kP, 300), 2);
  const std::uint64_t id = r.sim.submit(Side::Buy, kP, 200, 5);
  r.step(add_ev(7, Side::Sell, kP + 1000, 100), 20);
  EXPECT_EQ(r.sim.order(id).ahead, 800u);

  r.step(cancel_ev(1, 200), 21);  // order 1 now 300
  EXPECT_EQ(r.sim.order(id).ahead, 600u);
  r.step(del_ev(2), 22);  // 300 shares leave
  EXPECT_EQ(r.sim.order(id).ahead, 300u);
  r.step(repl_ev(1, 9, kP, 100), 23);  // old order 1 (300 left) leaves; new one goes behind us
  EXPECT_EQ(r.sim.order(id).ahead, 0u);
  EXPECT_EQ(r.sim.order(id).state, OrderState::Working);
}

TEST(FillSimulator, OrdersBehindUsDoNotChangeAhead) {
  Rig r;
  r.step(add_ev(1, Side::Buy, kP, 500), 1);
  const std::uint64_t id = r.sim.submit(Side::Buy, kP, 100, 2);
  r.step(add_ev(2, Side::Buy, kP, 100), 20);  // arrival processed first, then this joins behind
  EXPECT_EQ(r.sim.order(id).ahead, 500u);
  r.step(cancel_ev(2, 50), 21);
  r.step(del_ev(2), 22);
  EXPECT_EQ(r.sim.order(id).ahead, 500u);
  EXPECT_EQ(r.sim.order(id).state, OrderState::Working);
}

TEST(FillSimulator, TradeThroughFillsTheWholeRemainderOnceTheLineAheadIsGone) {
  Rig r;
  r.step(add_ev(1, Side::Buy, kP, 500), 1);
  r.step(add_ev(2, Side::Buy, kP - kTick, 300), 2);
  const std::uint64_t id = r.sim.submit(Side::Buy, kP, 200, 5);
  r.step(add_ev(7, Side::Sell, kP + 1000, 100), 20);
  EXPECT_EQ(r.sim.order(id).ahead, 500u);

  r.step(exec_ev(1, 500), 29);  // a sweep eats the line ahead of us...
  EXPECT_EQ(r.sim.order(id).state, OrderState::Working);
  r.step(exec_ev(2, 100), 30);  // ...and continues one tick BELOW ours: the market traded through us
  EXPECT_EQ(r.sim.order(id).state, OrderState::Filled);
  EXPECT_EQ(r.sim.order(id).remaining, 0u);
  ASSERT_EQ(r.sim.fills().size(), 1u);
  EXPECT_TRUE(r.sim.fills()[0].trade_through);
  EXPECT_EQ(r.sim.fills()[0].qty, 200u);
  EXPECT_EQ(r.sim.fills()[0].price, kP);
  EXPECT_EQ(r.sim.position(), 200);
  EXPECT_EQ(r.sim.price_priority_violations(), 0u);
}

TEST(FillSimulator, StrictModeIgnoresWorsePriceExecutionsWhileOrdersAreStillAhead) {
  Rig r;
  r.step(add_ev(1, Side::Buy, kP, 500), 1);
  r.step(add_ev(2, Side::Buy, kP - kTick, 300), 2);
  const std::uint64_t id = r.sim.submit(Side::Buy, kP, 200, 5);
  r.step(add_ev(7, Side::Sell, kP + 1000, 100), 20);
  r.step(exec_ev(2, 100), 30);  // lower bid executes although a better bid is still resting
  EXPECT_EQ(r.sim.order(id).state, OrderState::Working);
  EXPECT_EQ(r.sim.order(id).ahead, 500u);
  EXPECT_EQ(r.sim.price_priority_violations(), 1u);
  EXPECT_EQ(r.sim.position(), 0);
}

TEST(FillSimulator, LenientModeFillsOnWorsePriceExecutionsEvenWithOrdersAhead) {
  Rig r(SimConfig{10, 0.0, false});
  r.step(add_ev(1, Side::Buy, kP, 500), 1);
  r.step(add_ev(2, Side::Buy, kP - kTick, 300), 2);
  const std::uint64_t id = r.sim.submit(Side::Buy, kP, 200, 5);
  r.step(add_ev(7, Side::Sell, kP + 1000, 100), 20);
  r.step(exec_ev(2, 100), 30);
  EXPECT_EQ(r.sim.order(id).state, OrderState::Filled);
  EXPECT_TRUE(r.sim.fills()[0].trade_through);
  EXPECT_EQ(r.sim.price_priority_violations(), 1u);
}

TEST(FillSimulator, SellSideMirrorsBuySide) {
  Rig r;
  r.step(add_ev(1, Side::Sell, kP, 100), 1);
  const std::uint64_t id = r.sim.submit(Side::Sell, kP, 100, 2);
  r.step(add_ev(9, Side::Buy, kP - 1000, 10), 20);
  EXPECT_EQ(r.sim.order(id).ahead, 100u);
  r.step(exec_ev(1, 100), 21);
  EXPECT_EQ(r.sim.order(id).ahead, 0u);
  r.step(add_ev(2, Side::Sell, kP, 100), 22);
  r.step(exec_ev(2, 100), 23);
  EXPECT_EQ(r.sim.order(id).state, OrderState::Filled);
  EXPECT_EQ(r.sim.position(), -100);
  EXPECT_NEAR(r.sim.cash(), 10000.0, 1e-6);

  // A sell is traded through by an ask ABOVE its price.
  Rig q;
  q.step(add_ev(1, Side::Sell, kP + kTick, 100), 1);
  q.step(add_ev(2, Side::Sell, kP + kTick, 100), 2);
  const std::uint64_t id2 = q.sim.submit(Side::Sell, kP, 100, 3);
  q.step(add_ev(9, Side::Buy, kP - 1000, 10), 20);
  q.step(exec_ev(1, 50), 21);
  EXPECT_EQ(q.sim.order(id2).state, OrderState::Filled);
  EXPECT_TRUE(q.sim.fills()[0].trade_through);
}

TEST(FillSimulator, PostOnlyRejectsOrdersThatWouldCross) {
  Rig r;
  r.step(add_ev(1, Side::Sell, kP + kTick, 100), 1);
  const std::uint64_t cross = r.sim.submit(Side::Buy, kP + kTick, 100, 2);
  const std::uint64_t ok = r.sim.submit(Side::Buy, kP, 100, 2);
  r.step(add_ev(2, Side::Buy, kP - kTick, 10), 20);
  EXPECT_EQ(r.sim.order(cross).state, OrderState::Rejected);
  EXPECT_EQ(r.sim.order(cross).reject, RejectReason::WouldCross);
  EXPECT_EQ(r.sim.order(ok).state, OrderState::Working);
  EXPECT_EQ(r.sim.order(ok).initial_ahead, 0u);
  EXPECT_EQ(r.sim.rejected_would_cross(), 1u);
  EXPECT_FALSE(r.sim.request_cancel(cross, 21));
}

TEST(FillSimulator, ZeroQuantityIsRejectedImmediately) {
  Rig r;
  const std::uint64_t id = r.sim.submit(Side::Buy, kP, 0, 1);
  EXPECT_EQ(r.sim.order(id).state, OrderState::Rejected);
  EXPECT_EQ(r.sim.order(id).reject, RejectReason::ZeroQty);
  EXPECT_EQ(r.sim.rejected_zero_qty(), 1u);
  EXPECT_FALSE(r.sim.request_cancel(id, 2));
  EXPECT_FALSE(r.sim.request_cancel(999, 2));
}

TEST(FillSimulator, CancelTakesEffectAfterLatencyAndCanLoseTheRace) {
  Rig r;
  r.step(add_ev(1, Side::Buy, kP, 100), 1);
  const std::uint64_t a = r.sim.submit(Side::Buy, kP, 100, 2);
  r.step(add_ev(9, Side::Sell, kP + 1000, 10), 20);
  r.step(exec_ev(1, 100), 22);
  EXPECT_EQ(r.sim.order(a).ahead, 0u);
  r.step(add_ev(2, Side::Buy, kP, 200), 23);
  EXPECT_TRUE(r.sim.request_cancel(a, 25));  // reaches the book at 35

  r.step(exec_ev(2, 60), 34);  // still working: partial fill
  EXPECT_EQ(r.sim.order(a).state, OrderState::PartiallyFilled);
  EXPECT_EQ(r.sim.position(), 60);
  r.step(add_ev(3, Side::Buy, kP - kTick, 5), 36);  // cancel arrives
  EXPECT_EQ(r.sim.order(a).state, OrderState::Cancelled);
  EXPECT_EQ(r.sim.order(a).remaining, 40u);
  EXPECT_EQ(r.sim.order(a).done_ts, 35u);
  r.step(exec_ev(2, 40), 40);  // no longer ours
  EXPECT_EQ(r.sim.position(), 60);
  EXPECT_EQ(r.sim.late_cancels(), 0u);

  // The race: filled at 31, cancel requested at 25 arrives at 35 -> too late.
  Rig q;
  q.step(add_ev(1, Side::Buy, kP, 100), 1);
  const std::uint64_t b = q.sim.submit(Side::Buy, kP, 100, 2);
  q.step(add_ev(9, Side::Sell, kP + 1000, 10), 20);
  q.step(exec_ev(1, 100), 22);
  q.step(add_ev(2, Side::Buy, kP, 200), 23);
  EXPECT_TRUE(q.sim.request_cancel(b, 25));
  q.step(exec_ev(2, 100), 31);
  EXPECT_EQ(q.sim.order(b).state, OrderState::Filled);
  q.step(add_ev(3, Side::Buy, kP - kTick, 5), 36);
  EXPECT_EQ(q.sim.order(b).state, OrderState::Filled);
  EXPECT_EQ(q.sim.late_cancels(), 1u);
}

TEST(FillSimulator, ExecutionBehindUsWhileOrdersAreAheadIsAFifoViolation) {
  Rig r;
  r.step(add_ev(1, Side::Buy, kP, 500), 1);
  const std::uint64_t id = r.sim.submit(Side::Buy, kP, 100, 2);
  r.step(add_ev(2, Side::Buy, kP, 100), 20);
  r.step(exec_ev(2, 50), 21);
  EXPECT_EQ(r.sim.fifo_violations(), 1u);
  EXPECT_EQ(r.sim.order(id).state, OrderState::Working);
  EXPECT_EQ(r.sim.order(id).ahead, 500u);
  EXPECT_EQ(r.sim.position(), 0);
}

TEST(FillSimulator, FeesAndMarkToMarket) {
  Rig r(SimConfig{10, 0.001});
  r.step(add_ev(1, Side::Buy, kP, 100), 1);
  r.sim.submit(Side::Buy, kP, 200, 2);
  r.step(add_ev(9, Side::Sell, kP + 1000, 10), 20);
  r.step(exec_ev(1, 100), 21);
  r.step(add_ev(2, Side::Buy, kP, 200), 22);
  r.step(exec_ev(2, 200), 23);
  EXPECT_EQ(r.sim.position(), 200);
  EXPECT_NEAR(r.sim.cash(), -20000.2, 1e-6);
  EXPECT_NEAR(r.sim.mark_pnl(100.05), 9.8, 1e-6);
}

TEST(FillSimulator, ArrivalSeesTheBookAsItStoodBeforeTheTriggeringEvent) {
  Rig r(SimConfig{100, 0.0});
  r.step(add_ev(1, Side::Buy, kP, 100), 1);
  const std::uint64_t id = r.sim.submit(Side::Buy, kP, 100, 10);  // arrives at 110
  r.step(add_ev(2, Side::Buy, kP, 700), 50);                      // before arrival: counts as ahead
  r.step(add_ev(3, Side::Buy, kP, 900), 110);                     // at arrival time: still behind us
  EXPECT_EQ(r.sim.order(id).ahead, 800u);
  r.step(add_ev(9, Side::Sell, kP + 1000, 10), 111);
  EXPECT_EQ(r.sim.order(id).ahead, 800u);
}

// Differential test: our tracked `ahead` must equal the queue position the same order would
// have if it had been inserted into a real book copy at its arrival time.
namespace {

constexpr OrderId kOurBase = 1'000'000'000ULL;

struct Active {
  std::uint64_t sim_id = 0;
  OrderId shadow_id = 0;
  Side side = Side::Buy;
  Price price = 0;
  Qty qty = 0;
  Timestamp arrive = 0;
  Timestamp cancel_at = 0;
  Timestamp cancel_arrive = 0;
  bool placed = false;
  bool shadow_in = false;
  bool cancel_requested = false;
};

struct Counters {
  std::uint64_t compared = 0;
  std::uint64_t filled_orders = 0;
  std::uint64_t cancelled_orders = 0;
  std::uint64_t rejected_orders = 0;
};

Counters run_diff(std::uint64_t seed, int steps) {
  std::mt19937_64 rng(seed);
  auto rnd = [&rng](std::uint64_t lo, std::uint64_t hi) {
    return std::uniform_int_distribution<std::uint64_t>(lo, hi)(rng);
  };
  constexpr Price lo = 1000;
  constexpr Price hi = 1010;
  constexpr Price mid = 1005;  // bids live in [lo, mid], asks in [mid+1, hi]: the feed never crosses
  constexpr Timestamp latency = 25;

  OrderBook book;
  OrderBook shadow;
  FillSimulator sim(SimConfig{latency, 0.0});
  std::vector<OrderId> live;
  OrderId next_id = 1;
  OrderId shadow_next = kOurBase;
  std::optional<Active> act;
  Counters c;

  auto pick_live = [&]() -> std::optional<OrderId> {
    while (!live.empty()) {
      const std::size_t i = static_cast<std::size_t>(rnd(0, live.size() - 1));
      if (book.order_info(live[i])) return live[i];
      live[i] = live.back();
      live.pop_back();
    }
    return std::nullopt;
  };
  auto pick_side = [&]() { return rnd(0, 1) == 0 ? Side::Buy : Side::Sell; };
  auto pick_price = [&](Side s) {
    return s == Side::Buy ? static_cast<Price>(lo + rnd(0, mid - lo))
                          : static_cast<Price>(mid + 1 + rnd(0, hi - mid - 1));
  };

  for (int i = 0; i < steps; ++i) {
    const Timestamp ts = 100 + static_cast<Timestamp>(i) * 10;

    if (!act && i % 40 == 0) {
      Active a;
      a.side = pick_side();
      a.price = static_cast<Price>(lo + rnd(0, hi - lo));  // may cross: exercises post-only
      if (rnd(0, 3) != 0) {  // usually join the best price on our own side, like a market maker
        const auto best = a.side == Side::Buy ? book.best_bid() : book.best_ask();
        if (best) a.price = best->price;
      }
      a.qty = static_cast<Qty>(100 * rnd(1, 3));
      a.sim_id = sim.submit(a.side, a.price, a.qty, ts);
      a.shadow_id = shadow_next++;
      a.arrive = ts + latency;
      a.cancel_at = ts + rnd(400, 4000);
      act = a;
    }

    if (act) {
      Active& a = *act;
      if (!a.placed && a.arrive <= ts) {
        a.placed = true;
        const auto bid = book.best_bid();
        const auto ask = book.best_ask();
        const bool crosses = a.side == Side::Buy ? (ask && a.price >= ask->price)
                                                 : (bid && a.price <= bid->price);
        if (!crosses) {
          EXPECT_TRUE(shadow.add(a.shadow_id, a.side, a.price, a.qty));
          a.shadow_in = true;
        }
      }
      if (a.placed && a.cancel_requested && a.shadow_in && ts >= a.cancel_arrive) {
        shadow.remove(a.shadow_id);
        a.shadow_in = false;
      }
      if (a.placed && !a.cancel_requested && ts >= a.cancel_at) {
        a.cancel_requested = sim.request_cancel(a.sim_id, ts);
        a.cancel_arrive = ts + latency;
      }
    }

    // One random valid feed event.
    Event ev{};
    bool have = false;
    const std::uint64_t r = rnd(0, 99);
    if (r < 38) {
      const Side s = pick_side();
      ev = add_ev(next_id, s, pick_price(s), static_cast<Qty>(1 + rnd(0, 400)));
      live.push_back(next_id++);
      have = true;
    } else if (const auto id = pick_live()) {
      const auto info = *book.order_info(*id);
      if (r < 55 && info.qty > 1) {
        ev = cancel_ev(*id, static_cast<Qty>(1 + rnd(0, info.qty - 2)));
        have = true;
      } else if (r < 80) {
        // Half the time execute the front order of the best level, like a real aggressor.
        OrderId target = *id;
        if (rnd(0, 1) == 0) {
          const Side s = pick_side();
          const auto best = s == Side::Buy ? book.best_bid() : book.best_ask();
          if (best) target = book.queue_at(s, best->price).front().id;
        }
        const Qty tq = book.order_info(target)->qty;
        ev = exec_ev(target, rnd(0, 1) == 0 ? tq : static_cast<Qty>(1 + rnd(0, tq - 1)));
        have = true;
      } else if (r < 88) {
        ev = del_ev(*id);
        have = true;
      } else if (r < 96) {
        ev = repl_ev(*id, next_id, pick_price(info.side), static_cast<Qty>(1 + rnd(0, 400)));
        live.push_back(next_id++);
        have = true;
      }
    }
    if (!have) {
      const Side s = pick_side();
      ev = add_ev(next_id, s, pick_price(s), static_cast<Qty>(1 + rnd(0, 400)));
      live.push_back(next_id++);
    }

    sim.on_event(book, ev, ts);
    EXPECT_TRUE(apply_event(book, ev)) << "seed=" << seed << " step=" << i;
    EXPECT_TRUE(apply_event(shadow, ev)) << "seed=" << seed << " step=" << i;

    if (act && act->placed) {
      const SimOrder& o = sim.order(act->sim_id);
      if (act->shadow_in &&
          (o.state == OrderState::Working || o.state == OrderState::PartiallyFilled)) {
        const auto sh = shadow.qty_ahead(act->shadow_id);
        EXPECT_TRUE(sh.has_value());
        EXPECT_EQ(o.ahead, sh.value_or(~std::uint64_t{0})) << "seed=" << seed << " step=" << i;
        ++c.compared;
      }
      if (o.state == OrderState::Filled || o.state == OrderState::Cancelled ||
          o.state == OrderState::Rejected) {
        if (o.state == OrderState::Filled) ++c.filled_orders;
        if (o.state == OrderState::Cancelled) ++c.cancelled_orders;
        if (o.state == OrderState::Rejected) ++c.rejected_orders;
        if (act->shadow_in) shadow.remove(act->shadow_id);
        act.reset();
      }
    }
    EXPECT_TRUE(book.check_invariants());
    EXPECT_TRUE(shadow.check_invariants());
    if (::testing::Test::HasFailure()) break;
  }
  return c;
}

}  // namespace

TEST(FillSimulatorDifferential, AheadMatchesQueueOfAnOrderInsertedIntoARealBook) {
  Counters total;
  for (const std::uint64_t seed : {1ULL, 2ULL, 3ULL, 4ULL, 5ULL, 42ULL, 2026ULL}) {
    const Counters c = run_diff(seed, 12000);
    total.compared += c.compared;
    total.filled_orders += c.filled_orders;
    total.cancelled_orders += c.cancelled_orders;
    total.rejected_orders += c.rejected_orders;
  }
  // The test must actually exercise the interesting paths, not pass vacuously.
  EXPECT_GT(total.compared, 5000u);
  EXPECT_GT(total.filled_orders, 20u);
  EXPECT_GT(total.cancelled_orders, 20u);
  RecordProperty("compared", static_cast<int>(total.compared));
  RecordProperty("filled", static_cast<int>(total.filled_orders));
  RecordProperty("cancelled", static_cast<int>(total.cancelled_orders));
  RecordProperty("rejected", static_cast<int>(total.rejected_orders));
}
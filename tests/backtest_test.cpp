#include <gtest/gtest.h>

#include <vector>

#include "tickline/backtest.hpp"

using namespace tickline;

namespace {

TimedEvent add(Timestamp ts, OrderId id, Side s, Price p, Qty q) {
  return TimedEvent{Event{id, 0, p, q, EventType::Add, s}, ts};
}

BacktestParams base() {
  BacktestParams p;
  p.lot = 100;
  p.depth = 3;
  p.threshold = 0.7;
  p.max_spread = 500;
  p.latency_ns = 10;
  p.hold_ns = 100;
  p.fee_per_share = 0.01;
  return p;
}

// bid 100.00 x1000, ask 100.01 x100 -> strong buy imbalance after the 2nd event.
std::vector<TimedEvent> scenario(Price ask_price = 1000100, Qty ask_qty = 100) {
  return {add(1, 1, Side::Buy, 1000000, 1000), add(2, 2, Side::Sell, ask_price, ask_qty),
          add(20, 3, Side::Buy, 999900, 10),   add(200, 4, Side::Buy, 999800, 10),
          add(300, 5, Side::Buy, 999700, 10)};
}

}  // namespace

TEST(Backtest, LongTradeFillsAndAccountsCorrectly) {
  const BacktestResult r = Backtester(base()).run(scenario());
  ASSERT_EQ(r.trades.size(), 1u);
  const Trade& t = r.trades[0];
  EXPECT_EQ(t.dir, 1);
  EXPECT_EQ(t.entry_ts, 12u);  // signal at ts 2 + latency 10
  EXPECT_EQ(t.exit_ts, 210u);  // exit decided at ts 200 + latency 10
  EXPECT_NEAR(t.entry_px, 100.01, 1e-9);
  EXPECT_NEAR(t.exit_px, 100.00, 1e-9);
  EXPECT_NEAR(t.gross, -1.0, 1e-6);
  EXPECT_NEAR(t.fees, 2.0, 1e-9);
  EXPECT_NEAR(t.net(), -3.0, 1e-6);
  EXPECT_EQ(r.book_rejects, 0u);
  EXPECT_EQ(r.unclosed, 0u);
}

TEST(Backtest, InvertedSignalTradesTheOtherWay) {
  BacktestParams p = base();
  p.invert = true;
  const BacktestResult r = Backtester(p).run(scenario());
  ASSERT_EQ(r.trades.size(), 1u);
  const Trade& t = r.trades[0];
  EXPECT_EQ(t.dir, -1);
  EXPECT_NEAR(t.entry_px, 100.00, 1e-9);  // sold into the bid
  EXPECT_NEAR(t.exit_px, 100.01, 1e-9);   // bought back at the ask
  EXPECT_NEAR(t.gross, -1.0, 1e-6);
}

TEST(Backtest, WideSpreadBlocksTrading) {
  const BacktestResult r = Backtester(base()).run(scenario(1002000, 100));  // 20-cent spread
  EXPECT_TRUE(r.trades.empty());
  EXPECT_EQ(r.entry_no_liquidity, 0u);
}

TEST(Backtest, TradingWindowIsRespected) {
  BacktestParams p = base();
  p.trade_from = 1000;
  EXPECT_TRUE(Backtester(p).run(scenario()).trades.empty());
}

TEST(Backtest, ThinBookMeansNoFill) {
  const BacktestResult r = Backtester(base()).run(scenario(1000100, 50));  // only 50 on offer
  EXPECT_TRUE(r.trades.empty());
  EXPECT_GE(r.entry_no_liquidity, 1u);
}

TEST(Backtest, SummaryStatistics) {
  const std::vector<Trade> trades = {
      Trade{0, 100'000'000, 1, 0.0, 0.0, 1.0, 0.0},
      Trade{0, 100'000'000, 1, 0.0, 0.0, -1.0, 0.0},
      Trade{0, 100'000'000, 1, 0.0, 0.0, 3.0, 0.0},
  };
  const Summary s = summarize(trades);
  EXPECT_EQ(s.n, 3u);
  EXPECT_NEAR(s.net, 3.0, 1e-9);
  EXPECT_NEAR(s.mean, 1.0, 1e-9);
  EXPECT_NEAR(s.stddev, 2.0, 1e-9);
  EXPECT_NEAR(s.tstat, 0.8660254, 1e-6);
  EXPECT_NEAR(s.win_rate, 2.0 / 3.0, 1e-9);
  EXPECT_NEAR(s.max_drawdown, 1.0, 1e-9);
  EXPECT_NEAR(s.avg_hold_ms, 100.0, 1e-9);
}

TEST(Backtest, EmptySummaryIsZero) {
  const Summary s = summarize({});
  EXPECT_EQ(s.n, 0u);
  EXPECT_EQ(s.net, 0.0);
}
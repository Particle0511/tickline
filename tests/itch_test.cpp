#include <gtest/gtest.h>

#include <cstdint>
#include <string>
#include <vector>

#include "test_utils.hpp"
#include "tickline/book_handler.hpp"
#include "tickline/itch.hpp"
#include "tickline/order_book.hpp"

using namespace tickline;

namespace {

class Msg {
 public:
  Msg& ch(char c) {
    b_.push_back(static_cast<std::uint8_t>(c));
    return *this;
  }
  Msg& u16(std::uint16_t v) { return put(v, 2); }
  Msg& u32(std::uint32_t v) { return put(v, 4); }
  Msg& u48(std::uint64_t v) { return put(v, 6); }
  Msg& u64(std::uint64_t v) { return put(v, 8); }
  Msg& sym(const std::string& s) {
    for (std::size_t i = 0; i < 8; ++i) ch(i < s.size() ? s[i] : ' ');
    return *this;
  }
  Msg& pad(std::size_t n) {
    b_.insert(b_.end(), n, std::uint8_t{0});
    return *this;
  }
  const std::vector<std::uint8_t>& bytes() const { return b_; }

 private:
  Msg& put(std::uint64_t v, int n) {
    for (int i = n - 1; i >= 0; --i) b_.push_back(static_cast<std::uint8_t>(v >> (8 * i)));
    return *this;
  }
  std::vector<std::uint8_t> b_;
};

constexpr std::uint64_t kTs = 1'000'000'000ULL;

Msg add_msg(char type, std::uint16_t loc, std::uint64_t id, char side, std::uint32_t qty,
            const std::string& sym, std::uint32_t px) {
  Msg m;
  m.ch(type).u16(loc).u16(0).u48(kTs).u64(id).ch(side).u32(qty).sym(sym).u32(px);
  if (type == 'F') m.u32(0);
  return m;
}

Msg exec_msg(char type, std::uint16_t loc, std::uint64_t id, std::uint32_t qty) {
  Msg m;
  m.ch(type).u16(loc).u16(0).u48(kTs).u64(id).u32(qty).u64(99);
  if (type == 'C') m.ch('Y').u32(1234);
  return m;
}

Msg cancel_msg(std::uint16_t loc, std::uint64_t id, std::uint32_t qty) {
  Msg m;
  m.ch('X').u16(loc).u16(0).u48(kTs).u64(id).u32(qty);
  return m;
}

Msg delete_msg(std::uint16_t loc, std::uint64_t id) {
  Msg m;
  m.ch('D').u16(loc).u16(0).u48(kTs).u64(id);
  return m;
}

Msg replace_msg(std::uint16_t loc, std::uint64_t old_id, std::uint64_t new_id, std::uint32_t qty,
                std::uint32_t px) {
  Msg m;
  m.ch('U').u16(loc).u16(0).u48(kTs).u64(old_id).u64(new_id).u32(qty).u32(px);
  return m;
}

Msg dir_msg(std::uint16_t loc, const std::string& sym) {
  Msg m;
  m.ch('R').u16(loc).u16(0).u48(kTs).sym(sym).pad(20);
  return m;
}

std::vector<std::uint8_t> stream(const std::vector<Msg>& msgs) {
  std::vector<std::uint8_t> out;
  for (const Msg& m : msgs) {
    const std::size_t n = m.bytes().size();
    out.push_back(static_cast<std::uint8_t>(n >> 8));
    out.push_back(static_cast<std::uint8_t>(n & 0xFF));
    out.insert(out.end(), m.bytes().begin(), m.bytes().end());
  }
  return out;
}

struct Collect : itch::NullHandler {
  std::vector<itch::AddOrder> adds;
  std::vector<itch::OrderExecuted> execs;
  std::vector<itch::OrderCancel> cancels;
  std::vector<itch::OrderDelete> deletes;
  std::vector<itch::OrderReplace> replaces;
  std::vector<std::string> symbols;

  void on_add(const itch::AddOrder& m) { adds.push_back(m); }
  void on_execute(const itch::OrderExecuted& m) { execs.push_back(m); }
  void on_cancel(const itch::OrderCancel& m) { cancels.push_back(m); }
  void on_delete(const itch::OrderDelete& m) { deletes.push_back(m); }
  void on_replace(const itch::OrderReplace& m) { replaces.push_back(m); }
  void on_directory(const itch::StockDirectory& m) {
    symbols.emplace_back(itch::trim_symbol(m.symbol));
  }
};

}  // namespace

TEST(Itch, ReadsBigEndian) {
  const std::uint8_t b[8] = {0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08};
  EXPECT_EQ(itch::be16(b), 0x0102u);
  EXPECT_EQ(itch::be32(b), 0x01020304u);
  EXPECT_EQ(itch::be48(b), 0x010203040506ULL);
  EXPECT_EQ(itch::be64(b), 0x0102030405060708ULL);
}

TEST(Itch, DecodesAddOrder) {
  const auto data = stream({add_msg('A', 7, 0x0102030405060708ULL, 'B', 500, "AAPL", 1'234'500)});
  Collect c;
  const auto st = itch::parse_stream(data.data(), data.size(), c);
  ASSERT_EQ(c.adds.size(), 1u);
  const auto& a = c.adds[0];
  EXPECT_EQ(a.locate, 7u);
  EXPECT_EQ(a.ts, kTs);
  EXPECT_EQ(a.id, 0x0102030405060708ULL);
  EXPECT_EQ(a.side, Side::Buy);
  EXPECT_EQ(a.qty, 500u);
  EXPECT_EQ(a.price, 1'234'500u);
  EXPECT_EQ(st.messages, 1u);
  EXPECT_EQ(st.handled, 1u);
  EXPECT_FALSE(st.truncated);
}

TEST(Itch, DecodesAddWithMpid) {
  const auto data = stream({add_msg('F', 3, 11, 'S', 20, "MSFT", 5000)});
  Collect c;
  itch::parse_stream(data.data(), data.size(), c);
  ASSERT_EQ(c.adds.size(), 1u);
  EXPECT_EQ(c.adds[0].side, Side::Sell);
  EXPECT_EQ(c.adds[0].price, 5000u);
}

TEST(Itch, RejectsBadSideIndicator) {
  const auto data = stream({add_msg('A', 1, 1, 'X', 10, "AAPL", 100)});
  Collect c;
  const auto st = itch::parse_stream(data.data(), data.size(), c);
  EXPECT_TRUE(c.adds.empty());
  EXPECT_EQ(st.malformed, 1u);
}

TEST(Itch, DecodesExecuteCancelDeleteReplace) {
  const auto data = stream({exec_msg('E', 1, 10, 5), exec_msg('C', 1, 11, 6), cancel_msg(1, 12, 7),
                            delete_msg(1, 13), replace_msg(1, 14, 15, 8, 900)});
  Collect c;
  const auto st = itch::parse_stream(data.data(), data.size(), c);
  EXPECT_EQ(st.handled, 5u);
  ASSERT_EQ(c.execs.size(), 2u);
  EXPECT_EQ(c.execs[0].id, 10u);
  EXPECT_EQ(c.execs[0].qty, 5u);
  EXPECT_EQ(c.execs[1].id, 11u);
  EXPECT_EQ(c.execs[1].qty, 6u);
  ASSERT_EQ(c.cancels.size(), 1u);
  EXPECT_EQ(c.cancels[0].qty, 7u);
  ASSERT_EQ(c.deletes.size(), 1u);
  EXPECT_EQ(c.deletes[0].id, 13u);
  ASSERT_EQ(c.replaces.size(), 1u);
  EXPECT_EQ(c.replaces[0].old_id, 14u);
  EXPECT_EQ(c.replaces[0].new_id, 15u);
  EXPECT_EQ(c.replaces[0].qty, 8u);
  EXPECT_EQ(c.replaces[0].price, 900u);
}

TEST(Itch, DecodesStockDirectoryAndTrimsSymbol) {
  const auto data = stream({dir_msg(42, "AAPL"), dir_msg(43, "BRKA")});
  Collect c;
  itch::parse_stream(data.data(), data.size(), c);
  ASSERT_EQ(c.symbols.size(), 2u);
  EXPECT_EQ(c.symbols[0], "AAPL");
  EXPECT_EQ(c.symbols[1], "BRKA");
}

TEST(Itch, SkipsUnknownTypes) {
  Msg sys;
  sys.ch('S').u16(0).u16(0).u48(kTs).ch('O');  // 12-byte system event
  const auto data = stream({sys, delete_msg(1, 5)});
  Collect c;
  const auto st = itch::parse_stream(data.data(), data.size(), c);
  EXPECT_EQ(st.messages, 2u);
  EXPECT_EQ(st.skipped, 1u);
  EXPECT_EQ(st.handled, 1u);
  EXPECT_EQ(c.deletes.size(), 1u);
}

TEST(Itch, WrongLengthIsMalformedNotDecoded) {
  Msg bad;
  bad.ch('D').u16(1).u16(0).u48(kTs).pad(7);  // 18 bytes, should be 19
  const auto data = stream({bad, delete_msg(1, 5)});
  Collect c;
  const auto st = itch::parse_stream(data.data(), data.size(), c);
  EXPECT_EQ(st.malformed, 1u);
  EXPECT_EQ(st.handled, 1u);
  EXPECT_EQ(c.deletes.size(), 1u);
}

TEST(Itch, TruncatedStreamStopsCleanly) {
  auto data = stream({delete_msg(1, 5)});
  data.push_back(0x00);
  data.push_back(0x13);  // header promises 19 bytes...
  data.push_back('D');   // ...but only 1 arrives
  Collect c;
  const auto st = itch::parse_stream(data.data(), data.size(), c);
  EXPECT_TRUE(st.truncated);
  EXPECT_EQ(st.handled, 1u);
  EXPECT_EQ(c.deletes.size(), 1u);
}

TEST(Itch, StrayTrailingByteIsTruncated) {
  auto data = stream({delete_msg(1, 5)});
  data.push_back(0x00);
  Collect c;
  const auto st = itch::parse_stream(data.data(), data.size(), c);
  EXPECT_TRUE(st.truncated);
}

TEST(BookApplier, AppliesOnlyTargetSymbol) {
  OrderBook book;
  BookApplier ap(book);
  ap.set_locate(7);
  const auto data = stream({
      add_msg('A', 7, 1, 'B', 100, "AAPL", 1000),
      add_msg('A', 7, 2, 'S', 50, "AAPL", 1010),
      add_msg('A', 9, 3, 'B', 999, "MSFT", 5000),  // other symbol: ignored
      exec_msg('E', 7, 1, 40),
      cancel_msg(7, 2, 10),
      replace_msg(7, 2, 4, 30, 1005),
      delete_msg(7, 77),  // unknown id: rejected
  });
  const auto st = itch::parse_stream(data.data(), data.size(), ap);
  EXPECT_EQ(st.handled, 7u);
  EXPECT_EQ(book.best_bid(), (Level{1000, 60}));
  EXPECT_EQ(book.best_ask(), (Level{1005, 30}));
  EXPECT_EQ(ap.applied(), 5u);
  EXPECT_EQ(ap.rejected(), 1u);
}

TEST(BookApplier, IgnoresEverythingUntilLocateSet) {
  OrderBook book;
  BookApplier ap(book);
  const auto data = stream({add_msg('A', 7, 1, 'B', 100, "AAPL", 1000)});
  itch::parse_stream(data.data(), data.size(), ap);
  EXPECT_EQ(book.order_count(), 0u);
  EXPECT_EQ(ap.applied(), 0u);
}
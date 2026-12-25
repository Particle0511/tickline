// libFuzzer target: random byte stream -> book operations, applied to the fast book and the
// reference book. Any disagreement in results, book state or queue order traps.

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "../tests/reference_book.hpp"
#include "tickline/order_book.hpp"

namespace {

struct Reader {
  const std::uint8_t* p;
  std::size_t n;
  std::uint8_t u8() {
    if (n == 0) return 0;
    --n;
    return *p++;
  }
};

void check(const tickline::ReferenceBook& ref, const tickline::OrderBook& fast) {
  using namespace tickline;
  constexpr std::size_t kAll = std::numeric_limits<std::size_t>::max();
  if (ref.best_bid() != fast.best_bid()) __builtin_trap();
  if (ref.best_ask() != fast.best_ask()) __builtin_trap();
  if (ref.order_count() != fast.order_count()) __builtin_trap();
  if (ref.bid_levels() != fast.bid_levels()) __builtin_trap();
  if (ref.ask_levels() != fast.ask_levels()) __builtin_trap();
  if (ref.bids(kAll) != fast.bids(kAll)) __builtin_trap();
  if (ref.asks(kAll) != fast.asks(kAll)) __builtin_trap();
  for (const Side s : {Side::Buy, Side::Sell}) {
    const std::vector<Level> lvls = s == Side::Buy ? ref.bids(kAll) : ref.asks(kAll);
    for (const Level& l : lvls) {
      if (ref.queue_at(s, l.price) != fast.queue_at(s, l.price)) __builtin_trap();
    }
  }
  for (OrderId id = 1; id <= 24; ++id) {
    if (ref.qty_ahead(id) != fast.qty_ahead(id)) __builtin_trap();
  }
  if (!fast.check_invariants()) __builtin_trap();
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using namespace tickline;
  Reader r{data, size};
  ReferenceBook ref;
  OrderBook fast;

  // Small id, price and quantity ranges force collisions; quantity 0 and unknown ids
  // exercise the invalid paths.
  while (r.n > 0) {
    const std::uint8_t op = r.u8() % 6;
    const OrderId id = 1 + r.u8() % 24;
    const OrderId id2 = 1 + r.u8() % 24;
    const Price price = 1000 + r.u8() % 12;
    const Qty qty = r.u8() % 40;
    const Side side = (r.u8() & 1) != 0 ? Side::Buy : Side::Sell;
    bool a = false;
    bool b = false;
    switch (op) {
      case 0:
      case 1:
        a = ref.add(id, side, price, qty);
        b = fast.add(id, side, price, qty);
        break;
      case 2:
        a = ref.cancel(id, qty);
        b = fast.cancel(id, qty);
        break;
      case 3:
        a = ref.execute(id, qty);
        b = fast.execute(id, qty);
        break;
      case 4:
        a = ref.remove(id);
        b = fast.remove(id);
        break;
      default:
        a = ref.replace(id, id2, price, qty);
        b = fast.replace(id, id2, price, qty);
        break;
    }
    if (a != b) __builtin_trap();
    check(ref, fast);
  }
  return 0;
}
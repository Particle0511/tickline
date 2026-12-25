// libFuzzer target: arbitrary bytes into the ITCH decoder and a book.
// Invariants: never crashes; every frame is counted exactly once; byte count stays in range.

#include <cstddef>
#include <cstdint>

#include "tickline/event.hpp"
#include "tickline/event_stream.hpp"
#include "tickline/itch.hpp"
#include "tickline/order_book.hpp"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  using namespace tickline;
  OrderBook book;
  auto sink = [&book](std::uint16_t, const Event& e) { apply_event(book, e); };
  EventStream handler(sink);
  const itch::Stats st = itch::parse_stream(data, size, handler);

  if (st.messages != st.handled + st.skipped + st.malformed) __builtin_trap();
  if (st.bytes > size) __builtin_trap();
  if (st.truncated != (st.bytes != size)) __builtin_trap();
  return 0;
}
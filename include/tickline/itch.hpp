#pragma once

// NASDAQ TotalView-ITCH 5.0 decoder.
// Input: frames of [2-byte big-endian length][message]. All fields big-endian.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>

#include "tickline/types.hpp"

namespace tickline::itch {

inline std::uint16_t be16(const std::uint8_t* p) noexcept {
  return static_cast<std::uint16_t>((std::uint32_t{p[0]} << 8) | std::uint32_t{p[1]});
}

inline std::uint32_t be32(const std::uint8_t* p) noexcept {
  return (std::uint32_t{p[0]} << 24) | (std::uint32_t{p[1]} << 16) | (std::uint32_t{p[2]} << 8) |
         std::uint32_t{p[3]};
}

inline std::uint64_t be48(const std::uint8_t* p) noexcept {
  std::uint64_t v = 0;
  for (std::size_t i = 0; i < 6; ++i) v = (v << 8) | std::uint64_t{p[i]};
  return v;
}

inline std::uint64_t be64(const std::uint8_t* p) noexcept {
  std::uint64_t v = 0;
  for (std::size_t i = 0; i < 8; ++i) v = (v << 8) | std::uint64_t{p[i]};
  return v;
}

inline constexpr std::size_t kAddSize = 36;        // 'A'
inline constexpr std::size_t kAddMpidSize = 40;    // 'F'
inline constexpr std::size_t kExecSize = 31;       // 'E'
inline constexpr std::size_t kExecPriceSize = 36;  // 'C'
inline constexpr std::size_t kCancelSize = 23;     // 'X'
inline constexpr std::size_t kDeleteSize = 19;     // 'D'
inline constexpr std::size_t kReplaceSize = 35;    // 'U'
inline constexpr std::size_t kDirectorySize = 39;  // 'R'

struct AddOrder {
  std::uint16_t locate;
  Timestamp ts;
  OrderId id;
  Side side;
  Qty qty;
  Price price;
};

struct OrderExecuted {
  std::uint16_t locate;
  Timestamp ts;
  OrderId id;
  Qty qty;
};

struct OrderCancel {
  std::uint16_t locate;
  Timestamp ts;
  OrderId id;
  Qty qty;
};

struct OrderDelete {
  std::uint16_t locate;
  Timestamp ts;
  OrderId id;
};

struct OrderReplace {
  std::uint16_t locate;
  Timestamp ts;
  OrderId old_id;
  OrderId new_id;
  Qty qty;
  Price price;
};

struct StockDirectory {
  std::uint16_t locate;
  std::array<char, 8> symbol;
};

inline std::string_view trim_symbol(const std::array<char, 8>& s) noexcept {
  std::size_t n = s.size();
  while (n > 0 && s[n - 1] == ' ') --n;
  return {s.data(), n};
}

// Derive from this and hide the callbacks you care about.
struct NullHandler {
  void on_add(const AddOrder&) {}
  void on_execute(const OrderExecuted&) {}
  void on_cancel(const OrderCancel&) {}
  void on_delete(const OrderDelete&) {}
  void on_replace(const OrderReplace&) {}
  void on_directory(const StockDirectory&) {}
};

struct Stats {
  std::uint64_t messages = 0;   // frames seen
  std::uint64_t handled = 0;    // decoded and delivered
  std::uint64_t skipped = 0;    // valid frame, message type we ignore
  std::uint64_t malformed = 0;  // known type, wrong length or bad field
  std::uint64_t bytes = 0;      // bytes consumed
  bool truncated = false;       // stream ended mid-frame
};

template <class H>
void dispatch(const std::uint8_t* p, std::size_t len, H& h, Stats& st) {
  ++st.messages;
  if (len == 0) {
    ++st.malformed;
    return;
  }
  const char type = static_cast<char>(p[0]);
  switch (type) {
    case 'A':
    case 'F': {
      if (len != (type == 'A' ? kAddSize : kAddMpidSize)) break;
      const char s = static_cast<char>(p[19]);
      if (s != 'B' && s != 'S') break;
      h.on_add(AddOrder{be16(p + 1), be48(p + 5), be64(p + 11),
                        s == 'B' ? Side::Buy : Side::Sell, be32(p + 20), be32(p + 32)});
      ++st.handled;
      return;
    }
    case 'E':
    case 'C': {
      if (len != (type == 'E' ? kExecSize : kExecPriceSize)) break;
      h.on_execute(OrderExecuted{be16(p + 1), be48(p + 5), be64(p + 11), be32(p + 19)});
      ++st.handled;
      return;
    }
    case 'X': {
      if (len != kCancelSize) break;
      h.on_cancel(OrderCancel{be16(p + 1), be48(p + 5), be64(p + 11), be32(p + 19)});
      ++st.handled;
      return;
    }
    case 'D': {
      if (len != kDeleteSize) break;
      h.on_delete(OrderDelete{be16(p + 1), be48(p + 5), be64(p + 11)});
      ++st.handled;
      return;
    }
    case 'U': {
      if (len != kReplaceSize) break;
      h.on_replace(OrderReplace{be16(p + 1), be48(p + 5), be64(p + 11), be64(p + 19),
                                be32(p + 27), be32(p + 31)});
      ++st.handled;
      return;
    }
    case 'R': {
      if (len != kDirectorySize) break;
      StockDirectory d{be16(p + 1), {}};
      std::memcpy(d.symbol.data(), p + 11, d.symbol.size());
      h.on_directory(d);
      ++st.handled;
      return;
    }
    default:
      ++st.skipped;
      return;
  }
  ++st.malformed;
}

template <class H>
Stats parse_stream(const std::uint8_t* data, std::size_t size, H& h) {
  Stats st;
  std::size_t off = 0;
  while (off + 2 <= size) {
    const std::size_t len = be16(data + off);
    if (off + 2 + len > size) break;
    off += 2;
    dispatch(data + off, len, h, st);
    off += len;
  }
  st.bytes = off;
  st.truncated = (off != size);
  return st;
}

}  // namespace tickline::itch
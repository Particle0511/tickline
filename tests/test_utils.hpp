#pragma once

#include <ostream>

#include "tickline/types.hpp"

namespace tickline {
inline void PrintTo(const Level& l, std::ostream* os) {
  *os << "{price=" << l.price << ", qty=" << l.qty << "}";
}
inline void PrintTo(const QueuedOrder& q, std::ostream* os) {
  *os << "{id=" << q.id << ", qty=" << q.qty << "}";
}
}  // namespace tickline
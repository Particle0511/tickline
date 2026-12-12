#pragma once

#include <ostream>

#include "tickline/types.hpp"

namespace tickline {
inline void PrintTo(const Level& l, std::ostream* os) {
  *os << "{price=" << l.price << ", qty=" << l.qty << "}";
}
}  // namespace tickline
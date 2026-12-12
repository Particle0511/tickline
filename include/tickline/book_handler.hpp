#pragma once

#include <cstdint>

#include "tickline/itch.hpp"
#include "tickline/order_book.hpp"

namespace tickline {

// Applies ITCH events for ONE stock (selected by stock locate) to an OrderBook.
// Ignores everything until set_locate() is called.
class BookApplier : public itch::NullHandler {
 public:
  explicit BookApplier(OrderBook& book) : book_(book) {}

  void set_locate(std::uint16_t locate) noexcept {
    locate_ = locate;
    active_ = true;
  }

  void on_add(const itch::AddOrder& m) {
    if (mine(m.locate)) tally(book_.add(m.id, m.side, m.price, m.qty));
  }
  void on_execute(const itch::OrderExecuted& m) {
    if (mine(m.locate)) tally(book_.execute(m.id, m.qty));
  }
  void on_cancel(const itch::OrderCancel& m) {
    if (mine(m.locate)) tally(book_.cancel(m.id, m.qty));
  }
  void on_delete(const itch::OrderDelete& m) {
    if (mine(m.locate)) tally(book_.remove(m.id));
  }
  void on_replace(const itch::OrderReplace& m) {
    if (mine(m.locate)) tally(book_.replace(m.old_id, m.new_id, m.price, m.qty));
  }

  std::uint64_t applied() const noexcept { return applied_; }
  std::uint64_t rejected() const noexcept { return rejected_; }

 private:
  bool mine(std::uint16_t locate) const noexcept { return active_ && locate == locate_; }
  void tally(bool ok) noexcept {
    if (ok) {
      ++applied_;
    } else {
      ++rejected_;
    }
  }

  OrderBook& book_;
  std::uint16_t locate_ = 0;
  bool active_ = false;
  std::uint64_t applied_ = 0;
  std::uint64_t rejected_ = 0;
};

}  // namespace tickline
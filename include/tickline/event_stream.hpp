#pragma once

#include <cstdint>
#include <utility>

#include "tickline/event.hpp"
#include "tickline/itch.hpp"

namespace tickline {

// Converts ITCH book messages (all stocks) into Events and passes (locate, Event) to F.
template <class F>
class EventStream : public itch::NullHandler {
 public:
  explicit EventStream(F f) : f_(std::move(f)) {}

  void on_add(const itch::AddOrder& m) {
    f_(m.locate, Event{m.id, 0, m.price, m.qty, EventType::Add, m.side});
  }
  void on_execute(const itch::OrderExecuted& m) {
    f_(m.locate, Event{m.id, 0, 0, m.qty, EventType::Execute, Side::Buy});
  }
  void on_cancel(const itch::OrderCancel& m) {
    f_(m.locate, Event{m.id, 0, 0, m.qty, EventType::Cancel, Side::Buy});
  }
  void on_delete(const itch::OrderDelete& m) {
    f_(m.locate, Event{m.id, 0, 0, 0, EventType::Delete, Side::Buy});
  }
  void on_replace(const itch::OrderReplace& m) {
    f_(m.locate, Event{m.old_id, m.new_id, m.price, m.qty, EventType::Replace, Side::Buy});
  }

 private:
  F f_;
};

}  // namespace tickline
#pragma once

#include <cstdint>
#include <vector>

#include "tickline/itch.hpp"
#include "tickline/order_book.hpp"
#include "tickline/types.hpp"

namespace tickline {

enum class EventType : std::uint8_t { Add, Execute, Cancel, Delete, Replace };

// Compact, pre-decoded book event (32 bytes).
struct Event {
  OrderId id;
  OrderId new_id;
  Price price;
  Qty qty;
  EventType type;
  Side side;
};

inline bool apply_event(OrderBook& b, const Event& e) {
  switch (e.type) {
    case EventType::Add:
      return b.add(e.id, e.side, e.price, e.qty);
    case EventType::Execute:
      return b.execute(e.id, e.qty);
    case EventType::Cancel:
      return b.cancel(e.id, e.qty);
    case EventType::Delete:
      return b.remove(e.id);
    case EventType::Replace:
      return b.replace(e.id, e.new_id, e.price, e.qty);
  }
  return false;
}

// Records the events of ONE stock (selected by stock locate).
class EventRecorder : public itch::NullHandler {
 public:
  EventRecorder(std::uint16_t locate, std::vector<Event>& out) : locate_(locate), out_(out) {}

  void on_add(const itch::AddOrder& m) {
    if (m.locate == locate_) out_.push_back(Event{m.id, 0, m.price, m.qty, EventType::Add, m.side});
  }
  void on_execute(const itch::OrderExecuted& m) {
    if (m.locate == locate_)
      out_.push_back(Event{m.id, 0, 0, m.qty, EventType::Execute, Side::Buy});
  }
  void on_cancel(const itch::OrderCancel& m) {
    if (m.locate == locate_) out_.push_back(Event{m.id, 0, 0, m.qty, EventType::Cancel, Side::Buy});
  }
  void on_delete(const itch::OrderDelete& m) {
    if (m.locate == locate_) out_.push_back(Event{m.id, 0, 0, 0, EventType::Delete, Side::Buy});
  }
  void on_replace(const itch::OrderReplace& m) {
    if (m.locate == locate_)
      out_.push_back(Event{m.old_id, m.new_id, m.price, m.qty, EventType::Replace, Side::Buy});
  }

 private:
  std::uint16_t locate_;
  std::vector<Event>& out_;
};

}  // namespace tickline
#pragma once
#include "core/domain.h"

#include <deque>
#include <stdexcept>

namespace browser {
// UI/services drain committed events on the owning sequence, after mutation.
class EventQueue {
 public:
  void publish(const Outcome& outcome) {
    if (outcome.status != ResultStatus::Applied)
      return;
    auto sequence = last_sequence_;
    for (const auto& event : outcome.events) {
      if (event.sequence != sequence + 1)
        throw std::logic_error("Event delivery out of order");
      sequence = event.sequence;
    }
    pending_.insert(pending_.end(), outcome.events.begin(), outcome.events.end());
    last_sequence_ = sequence;
  }
  std::optional<Event> take() {
    if (pending_.empty())
      return std::nullopt;
    auto event = pending_.front();
    pending_.pop_front();
    return event;
  }

 private:
  std::int64_t last_sequence_ = 0;
  std::deque<Event> pending_;
};
}  // namespace browser

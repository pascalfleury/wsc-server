#ifndef WSC_SERVER_SRC_SHAPING_STREAM_SLOT_H_
#define WSC_SERVER_SRC_SHAPING_STREAM_SLOT_H_

#include <algorithm>
#include <utility>

#include "absl/time/time.h"
#include "src/metrics/metrics.h"
#include "src/shaping/policy.h"

namespace wsc_server {

// Double-buffered latest-value slot of one output stream (DATAPATH.org,
// kLatestValue). Updates between two sends are coalesced: only the newest is
// sent. With a keepalive interval, the last sent value is repeated when
// nothing new arrives. Not thread-safe: lives on its adapter's strand.
template <class Value>
class StreamSlot {
 public:
  explicit StreamSlot(RateLimits limits, StreamCounters counters = {})
      : limits_(limits), counters_(counters) {}

  // Stores the newest value; it is sent at the next due Poll().
  void Update(Value value) {
    back_ = std::move(value);
    Count(counters_.updates);
    if (dirty_) Count(counters_.coalesced);  // the previous one is never sent
    dirty_ = true;
  }

  // The value to send now, or nullptr when nothing is due. The returned value
  // stays valid until the next Update() or Poll().
  const Value* Poll(absl::Time now) {
    return now < NextDeadline() ? nullptr : Take(now);
  }

  // The newest value if it has not been sent, however short ago the last send
  // was; nullptr when there is none. For an event that must not overtake it.
  const Value* Flush(absl::Time now) { return dirty_ ? Take(now) : nullptr; }

  // Whether the newest value has not been sent yet.
  [[nodiscard]] bool waiting() const { return dirty_; }
  [[nodiscard]] absl::Time last_sent() const { return last_sent_; }

  // When Poll() has something to send next; InfiniteFuture when nothing will
  // be due until the next Update().
  [[nodiscard]] absl::Time NextDeadline() const {
    if (dirty_) return last_sent_ + limits_.min_send_interval.Get();
    // A zero keepalive interval means no repeats at all: falls through to
    // InfiniteFuture() below.
    const absl::Duration keepalive = limits_.keepalive_interval.Get();
    if (has_front_ && keepalive > absl::ZeroDuration()) {
      return last_sent_ + keepalive;
    }
    return absl::InfiniteFuture();
  }

 private:
  const Value* Take(absl::Time now) {
    if (dirty_) {
      std::swap(front_, back_);
      dirty_ = false;
      has_front_ = true;
    } else {
      Count(counters_.repeats);
    }
    Count(counters_.sent);
    last_sent_ = now;
    return &front_;
  }

  static void Count(Counter* counter) {
    if (counter != nullptr) counter->Add();
  }

  RateLimits limits_;
  Value back_{};   // newest received
  Value front_{};  // last sent; repeated for keepalive
  bool dirty_ = false;
  bool has_front_ = false;
  absl::Time last_sent_ = absl::InfinitePast();
  StreamCounters counters_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_STREAM_SLOT_H_

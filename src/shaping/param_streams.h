#ifndef WSC_SERVER_SRC_SHAPING_PARAM_STREAMS_H_
#define WSC_SERVER_SRC_SHAPING_PARAM_STREAMS_H_

#include <algorithm>
#include <cstddef>
#include <functional>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

#include "absl/container/btree_map.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "libwsc/error.h"
#include "libwsc_server/value.h"
#include "src/shaping/policy.h"
#include "src/shaping/source_id.h"
#include "src/shaping/stream_slot.h"

namespace wsc_server {

// What an exclusive parameter does when the source that owns it is lost
// (F-28, F-29): sends the safe value, or holds the last one without it.
template <class Value>
struct ParamLoss {
  std::optional<Value> safe_value;
};

// The parameters of an event output (DATAPATH.org): one stream of its latest
// value per Key, and one owner at a time for the exclusive ones. Not
// thread-safe: lives on its adapter's strand.
template <class Key, class Value, class Less = std::less<>>
class ParamStreams {
 public:
  using Loss = ParamLoss<Value>;

  // With a keepalive interval, a value is repeated while the source that set it
  // is there.
  ParamStreams(RateLimits limits, StreamCounters counters,
               Live<size_t> max_streams = std::numeric_limits<size_t>::max())
      : limits_(limits), counters_(counters), max_streams_(max_streams) {}

  // Stores the newest value. With `on_loss`, which must outlive this, the
  // source becomes the owner. CONFIG_ERROR when another source is, or for one
  // parameter more than `max_streams`.
  absl::Status Update(SourceId source, const auto& key, Value value,
                      const Loss* on_loss) {
    auto it = streams_.find(key);
    if (it == streams_.end()) {
      if (streams_.size() >= max_streams_.Get()) {
        return wsc::Error(wsc::ErrorCode::kConfigError,
                          absl::StrCat("already ", max_streams_.Get(),
                                       " parameters (/limits/streams)"));
      }
      it =
          streams_
              .try_emplace(Key(key),
                           Stream{.slot = StreamSlot<Value>(limits_, counters_),
                                  .source = std::nullopt,
                                  .owner = std::nullopt,
                                  .on_loss = nullptr})
              .first;
    }
    Stream& stream = it->second;
    if (stream.owner && *stream.owner != source) {
      return wsc::Error(wsc::ErrorCode::kConfigError,
                        "another source controls this parameter");
    }
    if (on_loss != nullptr) {
      stream.owner = source;
      stream.on_loss = on_loss;
    }
    stream.source = source;
    stream.slot.Update(std::move(value));
    return absl::OkStatus();
  }

  [[nodiscard]] size_t size() const { return streams_.size(); }
  [[nodiscard]] bool contains(const auto& key) const {
    return streams_.contains(key);
  }

  // The source is lost: the parameters it owns apply their loss action.
  void Remove(SourceId source) {
    for (auto& [key, stream] : streams_) {
      if (stream.source == source) stream.source = std::nullopt;
      if (stream.owner != source) continue;
      stream.owner = std::nullopt;
      if (stream.on_loss->safe_value) {
        stream.slot.Update(*stream.on_loss->safe_value);
      }
    }
  }

  // Calls send(key, value) for each value that waits, from key `first` on
  // while `belongs(key)`: what was set before an event goes out before it.
  void Flush(absl::Time now, const auto& first, auto belongs, auto send) {
    for (auto it = streams_.lower_bound(first);
         it != streams_.end() && belongs(it->first); ++it) {
      if (const Value* value = it->second.slot.Flush(now)) {
        send(it->first, *value);
      }
    }
  }

  // Calls send(key, value) for each value that is due, the one that waits
  // longest first, unless ready_at(key), when its device takes more, is
  // later. Returns when to call again.
  absl::Time Poll(absl::Time now, auto ready_at, auto send) {
    absl::Time next = absl::InfiniteFuture();
    absl::erase_if(streams_, [now](const auto& entry) {
      const Stream& stream = entry.second;
      return Deadline(stream) == absl::InfiniteFuture() && !stream.owner &&
             now - stream.slot.last_sent() > kForgetAfter;
    });
    due_.clear();
    for (auto& entry : streams_) {
      const absl::Time deadline = Deadline(entry.second);
      if (deadline <= now) {
        due_.push_back(&entry);
      } else {
        next = std::min(next, deadline);
      }
    }
    // Not by deadline: the interval may change while this sorts.
    std::ranges::stable_sort(due_, {}, [](const auto* entry) {
      return entry->second.slot.last_sent();
    });
    for (auto* entry : due_) {
      const absl::Time ready = ready_at(entry->first);
      if (ready > now) {
        next = std::min(next, ready);
        continue;
      }
      if (const Value* value = entry->second.slot.Poll(now)) {
        send(entry->first, *value);
      }
      // Still waits when the interval has just grown.
      next = std::min(next, Deadline(entry->second));
    }
    return next;
  }

 private:
  // How long an unused parameter is remembered.
  static constexpr absl::Duration kForgetAfter = absl::Minutes(1);

  struct Stream {
    StreamSlot<Value> slot;
    std::optional<SourceId> source;  // that set the value; none: it is lost
    // Exclusive parameters only: the source that writes it, and its
    // entry's loss action.
    std::optional<SourceId> owner;
    const Loss* on_loss = nullptr;
  };
  using Map = absl::btree_map<Key, Stream, Less>;

  static absl::Time Deadline(const Stream& stream) {
    return stream.source || stream.slot.waiting() ? stream.slot.NextDeadline()
                                                  : absl::InfiniteFuture();
  }

  const RateLimits limits_;
  const StreamCounters counters_;
  const Live<size_t> max_streams_;
  Map streams_;
  std::vector<typename Map::value_type*> due_;  // reused by Poll()
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_PARAM_STREAMS_H_

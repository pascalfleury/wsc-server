#ifndef WSC_SERVER_SRC_SHAPING_UNIVERSE_STREAM_H_
#define WSC_SERVER_SRC_SHAPING_UNIVERSE_STREAM_H_

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/time/time.h"
#include "libwsc_server/value.h"
#include "src/metrics/metrics.h"
#include "src/shaping/policy.h"
#include "src/shaping/range_locks.h"
#include "src/shaping/source_id.h"
#include "src/shaping/stream_slot.h"
#include "src/shaping/universe_merge.h"

namespace wsc_server {

// Of a source that names none; as sACN's (E1.31 section 6.2.3).
inline constexpr uint8_t kDefaultPriority = 100;

// What a stream does when its last source is gone (D-23).
enum class LossAction : uint8_t {
  kHold,     // keep sending the last value (lighting default)
  kRelease,  // stop sending; sACN sends stream termination. Not with
             // exclusive ranges (D-23): those hold their loss values.
};

// Channel range tables by universe (D-23).
using RangeTables = absl::flat_hash_map<uint16_t, RangeTable>;

// How the streams of a universe send.
struct UniversePolicy {
  RateLimits rates = DmxRates();
  // Sends channels 1 up to the highest that was written, not all (F-27).
  Live<bool> partial_dmx = false;
};

struct UniverseStreamConfig {
  std::function<UniversePolicy(uint16_t universe)> policy =
      [](uint16_t /*universe*/) { return UniversePolicy(); };
  UniverseMerge::Config merge;
  // kHold: each channel range applies its own loss action (D-23).
  LossAction loss_action = LossAction::kHold;
  // Per universe, the channel range table that replaces merge.ranges.
  RangeTables ranges;
  // Keeps the locked ranges of the streams that go; null: nobody does. Must
  // outlive the streams.
  RangeLocks* locks = nullptr;
  // Called when a stream begins or ends to be held() without having ended.
  std::function<void()> on_held = nullptr;
};

// One DMX-family output stream: the merge of its sources (D-22), shaped by a
// latest-value slot, with the loss action applied when the last source
// leaves (D-23). Not thread-safe: lives on its adapter's strand.
class UniverseStream {
 public:
  enum class Removal : uint8_t {
    kNotASource,  // nothing changed
    kRemaining,   // the merge changed, or the loss action took over
    kReleased,    // last source gone with kRelease: stop and drop the stream
  };

  // The stream `name`, whose universe picks its range table from
  // config.ranges and whose name picks its locks from config.locks.
  UniverseStream(const UniverseStreamConfig& config, StreamName name,
                 StreamCounters counters = {});

  [[nodiscard]] const StreamName& name() const { return name_; }

  // A slice from `source` at `priority`; see UniverseMerge::Apply().
  absl::Status Apply(SourceId source, uint8_t priority, uint16_t start_channel,
                     std::span<const uint8_t> values);

  Removal Remove(SourceId source);

  // No source feeds it any more; the loss action keeps it going.
  [[nodiscard]] bool held() const { return merge_.empty() && !ended_; }
  // Ends a held stream, unless it has a locked range. Returns whether the
  // stream ends: its output drops it when it next sends.
  bool End();
  // Ended, or released by its loss action.
  [[nodiscard]] bool ended() const { return ended_; }

  // The exclusive ranges whose owner was lost; see UniverseMerge.
  [[nodiscard]] const std::vector<LockedRange>& Locks() const {
    return merge_.Locks();
  }
  // Also in config.locks.
  bool Release(uint16_t first, uint16_t last);

  // The frame to send now, or nullptr; see StreamSlot::Poll().
  const UniverseFrame* Poll(absl::Time now) { return slot_.Poll(now); }
  // What to send of `frame`.
  [[nodiscard]] std::span<const uint8_t> ChannelsOf(
      const UniverseFrame& frame) const {
    return policy_.partial_dmx.Get() ? frame.written() : frame.data;
  }
  [[nodiscard]] absl::Time NextDeadline() const { return slot_.NextDeadline(); }
  // The priority of the last merge, kept while the loss action holds.
  [[nodiscard]] uint8_t priority() const { return priority_; }

 private:
  void Publish();
  // After whatever may change held() or ended().
  void ReportHeld();

  StreamName name_;
  UniversePolicy policy_;
  RangeLocks* locks_;
  LossAction loss_action_;
  UniverseMerge merge_;
  StreamSlot<UniverseFrame> slot_;
  UniverseFrame last_;  // last published
  uint8_t priority_ = 0;
  bool ended_ = false;
  std::function<void()> on_held_;
  bool reported_held_ = false;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_UNIVERSE_STREAM_H_

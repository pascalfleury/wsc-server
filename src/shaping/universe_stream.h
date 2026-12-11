#ifndef WSC_SERVER_SRC_SHAPING_UNIVERSE_STREAM_H_
#define WSC_SERVER_SRC_SHAPING_UNIVERSE_STREAM_H_

#include <cstdint>
#include <span>

#include "absl/status/status.h"
#include "absl/time/time.h"
#include "src/metrics/metrics.h"
#include "src/shaping/policy.h"
#include "src/shaping/source_id.h"
#include "src/shaping/stream_slot.h"
#include "src/shaping/universe_merge.h"

namespace wsc_server {

// What a stream does when its last source is gone (D-23).
enum class LossAction : uint8_t {
  kHold,       // keep sending the last value (lighting default)
  kRelease,    // stop sending; sACN sends stream termination
  kSafeValue,  // send the configured safe value, then hold it
};

struct UniverseStreamConfig {
  RateLimits limits;
  UniverseMerge::Config merge;
  LossAction loss_action = LossAction::kHold;
  UniverseFrame safe_value;  // for kSafeValue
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

  explicit UniverseStream(const UniverseStreamConfig& config,
                          StreamCounters counters = {})
      : config_(config), merge_(config.merge), slot_(config.limits, counters) {}

  // A slice from `source` at `priority`; see UniverseMerge::Apply().
  absl::Status Apply(SourceId source, uint8_t priority, uint16_t start_channel,
                     std::span<const uint8_t> values);

  Removal Remove(SourceId source);

  // The frame to send now, or nullptr; see StreamSlot::Poll().
  const UniverseFrame* Poll(absl::Time now) { return slot_.Poll(now); }
  [[nodiscard]] absl::Time NextDeadline() const { return slot_.NextDeadline(); }
  // The priority of the last merge, kept while the loss action holds.
  [[nodiscard]] uint8_t priority() const { return priority_; }

 private:
  void Publish();

  UniverseStreamConfig config_;
  UniverseMerge merge_;
  StreamSlot<UniverseFrame> slot_;
  uint8_t priority_ = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_UNIVERSE_STREAM_H_

#ifndef WSC_SERVER_SRC_SHAPING_UNIVERSE_STREAM_H_
#define WSC_SERVER_SRC_SHAPING_UNIVERSE_STREAM_H_

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "absl/container/flat_hash_map.h"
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
  kHold,     // keep sending the last value (lighting default)
  kRelease,  // stop sending; sACN sends stream termination. Not with
             // exclusive ranges (D-23): those hold their loss values.
};

// Channel range tables by universe (D-23).
using RangeTables = absl::flat_hash_map<uint16_t, RangeTable>;

struct UniverseStreamConfig {
  RateLimits limits;
  UniverseMerge::Config merge;
  // kHold: each channel range applies its own loss action (D-23).
  LossAction loss_action = LossAction::kHold;
  // Per universe, the channel range table that replaces merge.ranges.
  RangeTables ranges;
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

  // A stream of `universe`, which picks its range table from config.ranges.
  UniverseStream(const UniverseStreamConfig& config, uint16_t universe,
                 StreamCounters counters = {});

  // A slice from `source` at `priority`; see UniverseMerge::Apply().
  absl::Status Apply(SourceId source, uint8_t priority, uint16_t start_channel,
                     std::span<const uint8_t> values);

  Removal Remove(SourceId source);

  // The exclusive ranges whose owner was lost; see UniverseMerge.
  [[nodiscard]] std::vector<LockedRange> Locks() const {
    return merge_.Locks();
  }
  bool Release(uint16_t first, uint16_t last) {
    return merge_.Release(first, last);
  }

  // The frame to send now, or nullptr; see StreamSlot::Poll().
  const UniverseFrame* Poll(absl::Time now) { return slot_.Poll(now); }
  [[nodiscard]] absl::Time NextDeadline() const { return slot_.NextDeadline(); }
  // The priority of the last merge, kept while the loss action holds.
  [[nodiscard]] uint8_t priority() const { return priority_; }

 private:
  void Publish();

  LossAction loss_action_;
  UniverseMerge merge_;
  StreamSlot<UniverseFrame> slot_;
  UniverseFrame last_;  // last published
  uint8_t priority_ = 0;
};

// A stream of an output as an operator sees it: where it goes (a
// destination or a port) and its universe; for its locked ranges (D-23).
struct NamedStream {
  std::string where;
  uint16_t universe;
  UniverseStream* stream;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_UNIVERSE_STREAM_H_

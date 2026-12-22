#include "src/shaping/universe_stream.h"

#include <cstdint>
#include <span>

#include "absl/status/status.h"

namespace wsc_server {

namespace {

UniverseMerge::Config MergeConfig(const UniverseStreamConfig& config,
                                  uint16_t universe) {
  UniverseMerge::Config merge = config.merge;
  if (const auto it = config.ranges.find(universe); it != config.ranges.end()) {
    merge.ranges = it->second;
  }
  return merge;
}

}  // namespace

UniverseStream::UniverseStream(const UniverseStreamConfig& config,
                               uint16_t universe, StreamCounters counters)
    : loss_action_(config.loss_action),
      merge_(MergeConfig(config, universe)),
      slot_(config.limits, counters) {}

absl::Status UniverseStream::Apply(SourceId source, uint8_t priority,
                                   uint16_t start_channel,
                                   std::span<const uint8_t> values) {
  if (absl::Status status =
          merge_.Apply(source, priority, start_channel, values);
      !status.ok() || values.empty()) {
    return status;
  }
  // Ignored, with nobody else there: the last frame stays.
  if (!merge_.empty()) Publish();
  return absl::OkStatus();
}

UniverseStream::Removal UniverseStream::Remove(SourceId source) {
  if (!merge_.Remove(source)) return Removal::kNotASource;
  if (!merge_.empty()) {
    Publish();
    return Removal::kRemaining;
  }
  // A locked range keeps its loss values whatever the universe does.
  if (loss_action_ == LossAction::kRelease && merge_.Locks().empty()) {
    return Removal::kReleased;
  }
  if (UniverseFrame loss = merge_.LossFrame(last_); loss != last_) {
    last_ = loss;
    slot_.Update(last_);
  }
  return Removal::kRemaining;
}

void UniverseStream::Publish() {
  priority_ = merge_.priority();
  last_ = merge_.Merged();
  slot_.Update(last_);
}

}  // namespace wsc_server

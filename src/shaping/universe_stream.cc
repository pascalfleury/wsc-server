#include "src/shaping/universe_stream.h"

#include <cstdint>
#include <span>
#include <utility>

#include "absl/status/status.h"
#include "src/shaping/range_locks.h"
#include "src/shaping/universe_merge.h"

namespace wsc_server {

namespace {

UniverseMerge::Config MergeConfig(const UniverseStreamConfig& config,
                                  const StreamName& name) {
  UniverseMerge::Config merge = config.merge;
  if (const auto it = config.ranges.find(name.universe);
      it != config.ranges.end()) {
    merge.ranges = it->second;
  }
  if (config.locks != nullptr) merge.locks = config.locks->Of(name);
  return merge;
}

}  // namespace

UniverseStream::UniverseStream(const UniverseStreamConfig& config,
                               StreamName name, StreamCounters counters)
    : name_(std::move(name)),
      policy_(config.policy(name_.universe)),
      locks_(config.locks),
      loss_action_(config.loss_action),
      merge_(MergeConfig(config, name_)),
      slot_(policy_.rates, counters),
      on_held_(config.on_held) {}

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
  ReportHeld();
  return absl::OkStatus();
}

UniverseStream::Removal UniverseStream::Remove(SourceId source) {
  if (!merge_.Remove(source)) return Removal::kNotASource;
  if (locks_ != nullptr) locks_->Add(name_, merge_.Locks());
  if (!merge_.empty()) {
    Publish();
    return Removal::kRemaining;
  }
  // A locked range keeps its loss values whatever the universe does.
  if (loss_action_ == LossAction::kRelease && merge_.Locks().empty()) {
    ended_ = true;
    return Removal::kReleased;
  }
  if (UniverseFrame loss = merge_.LossFrame(last_); loss != last_) {
    last_ = loss;
    slot_.Update(last_);
  }
  ReportHeld();
  return Removal::kRemaining;
}

bool UniverseStream::End() {
  if (held() && merge_.Locks().empty()) ended_ = true;
  ReportHeld();
  return ended_;
}

bool UniverseStream::Release(uint16_t first, uint16_t last) {
  if (locks_ != nullptr) locks_->Release(name_, first, last);
  return merge_.Release(first, last);
}

void UniverseStream::ReportHeld() {
  if (held() == reported_held_) return;
  reported_held_ = held();
  if (on_held_) on_held_();
}

void UniverseStream::Publish() {
  priority_ = merge_.priority();
  last_ = merge_.Merged();
  slot_.Update(last_);
}

}  // namespace wsc_server

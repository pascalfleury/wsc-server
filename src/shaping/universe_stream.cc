#include "src/shaping/universe_stream.h"

#include <cstdint>
#include <span>

#include "absl/status/status.h"

namespace wsc_server {

absl::Status UniverseStream::Apply(SourceId source, uint8_t priority,
                                   uint16_t start_channel,
                                   std::span<const uint8_t> values) {
  if (absl::Status status =
          merge_.Apply(source, priority, start_channel, values);
      !status.ok() || values.empty()) {
    return status;
  }
  Publish();
  return absl::OkStatus();
}

UniverseStream::Removal UniverseStream::Remove(SourceId source) {
  if (!merge_.Remove(source)) return Removal::kNotASource;
  if (!merge_.empty()) {
    Publish();
    return Removal::kRemaining;
  }
  switch (config_.loss_action) {
    case LossAction::kHold:
      return Removal::kRemaining;
    case LossAction::kRelease:
      return Removal::kReleased;
    case LossAction::kSafeValue:
      slot_.Update(config_.safe_value);
      return Removal::kRemaining;
  }
  return Removal::kRemaining;
}

void UniverseStream::Publish() {
  priority_ = merge_.priority();
  slot_.Update(merge_.Merged());
}

}  // namespace wsc_server

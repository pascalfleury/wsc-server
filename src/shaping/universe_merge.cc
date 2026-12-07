#include "src/shaping/universe_merge.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "libwsc/error.h"

namespace wsc_server {

absl::Status UniverseMerge::Apply(SourceId source, uint8_t priority,
                                  uint16_t start_channel,
                                  std::span<const uint8_t> values) {
  if (absl::Status status =
          UniverseBuffer::CheckSlice(start_channel, values.size());
      !status.ok() || values.empty()) {
    return status;
  }
  auto it = std::ranges::find(sources_, source, &Source::id);
  if (it == sources_.end()) {
    if (sources_.size() >= config_.max_sources) {
      return wsc::Error(wsc::ErrorCode::kConfigError,
                        absl::StrCat("universe already has ",
                                     config_.max_sources, " sources"));
    }
    it = sources_.insert(
        sources_.end(),
        {.id = source, .priority = priority, .buffer = {}, .written = {}});
  }
  // Checked above: cannot fail.
  it->buffer.Apply(start_channel, values).IgnoreError();
  it->priority = priority;
  ++writes_;
  std::ranges::fill(it->written.begin() + (start_channel - 1),
                    it->written.begin() + (start_channel - 1) + values.size(),
                    writes_);
  return absl::OkStatus();
}

bool UniverseMerge::Remove(SourceId source) {
  return std::erase_if(sources_, [source](const Source& s) {
           return s.id == source;
         }) > 0;
}

uint8_t UniverseMerge::priority() const {
  uint8_t top = 0;
  for (const Source& s : sources_) top = std::max(top, s.priority);
  return top;
}

UniverseFrame UniverseMerge::Merged() const {
  UniverseFrame frame;
  const uint8_t top = priority();
  std::array<uint64_t, UniverseBuffer::kChannels> latest{};  // LTP
  size_t extent = 0;
  for (const Source& s : sources_) {
    if (s.priority != top) continue;
    extent = std::max(extent, s.buffer.extent());
    const std::span<const uint8_t> channels = s.buffer.Frame(false);
    for (size_t i = 0; i < channels.size(); ++i) {
      if (config_.arbitration == Arbitration::kPriorityHtp) {
        frame.data[i] = std::max(frame.data[i], channels[i]);
      } else if (s.written[i] > latest[i]) {
        latest[i] = s.written[i];
        frame.data[i] = channels[i];
      }
    }
  }
  frame.size = config_.partial_dmx ? extent : frame.data.size();
  return frame;
}

}  // namespace wsc_server

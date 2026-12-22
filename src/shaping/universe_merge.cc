#include "src/shaping/universe_merge.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "libwsc/error.h"

namespace wsc_server {

std::string_view ToString(RangeLoss loss) {
  return loss == RangeLoss::kSafeValue ? "safe_value" : "hold";
}

UniverseMerge::UniverseMerge(Config config) : config_(std::move(config)) {
  merge_.fill(config_.arbitration == Arbitration::kPriorityLtp
                  ? ChannelRange::Merge::kLtp
                  : ChannelRange::Merge::kHtp);
  for (const ChannelRange& range : config_.ranges) {
    if (range.first < 1 || range.first > range.last ||
        range.last > UniverseBuffer::kChannels) {
      continue;  // the config check refuses these
    }
    if (range.merge == ChannelRange::Merge::kExclusive) {
      exclusives_.push_back({.first = range.first,
                             .last = range.last,
                             .on_loss = range.on_loss,
                             .owner = std::nullopt,
                             .owner_priority = 0,
                             .holds = false});
    }
    for (size_t channel = range.first; channel <= range.last; ++channel) {
      const size_t i = channel - 1;
      const size_t k = channel - range.first;
      merge_[i] = range.merge;
      safe_on_loss_[i] = range.on_loss == RangeLoss::kSafeValue;
      safe_value_[i] = k < range.safe_value.size() ? range.safe_value[k] : 0;
    }
  }
  locks_ = std::move(config_.locks);
  for (const LockedRange& lock : locks_) {
    std::ranges::copy(lock.values, held_.begin() + (lock.first - 1));
    for (Exclusive& range : exclusives_) {
      range.holds |= range.first <= lock.last && lock.first <= range.last;
    }
  }
}

absl::Status UniverseMerge::Apply(SourceId source, uint8_t priority,
                                  uint16_t start_channel,
                                  std::span<const uint8_t> values) {
  if (absl::Status status =
          UniverseBuffer::CheckSlice(start_channel, values.size());
      !status.ok() || values.empty()) {
    return status;
  }
  // Locked channels ignore writes (F-29); a write to nothing else is no
  // source, or its priority would take the rest of the universe.
  const size_t end = start_channel + values.size() - 1;
  if (Locked(start_channel, end)) return absl::OkStatus();
  auto it = std::ranges::find(sources_, source, &Source::id);
  if (it == sources_.end()) {
    if (sources_.size() >= config_.max_sources.Get()) {
      return wsc::Error(wsc::ErrorCode::kConfigError,
                        absl::StrCat("universe already has ",
                                     config_.max_sources.Get(), " sources"));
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
  for (Exclusive& range : exclusives_) {
    if (range.last < start_channel || range.first > end ||
        Locked(std::max(range.first, start_channel),
               std::min<size_t>(range.last, end))) {
      continue;
    }
    if (!range.owner ||
        (*range.owner != source && priority > range.owner_priority)) {
      range.owner = source;
    }
    if (*range.owner == source) range.owner_priority = priority;
  }
  return absl::OkStatus();
}

bool UniverseMerge::Remove(SourceId source) {
  const auto it = std::ranges::find(sources_, source, &Source::id);
  if (it == sources_.end()) return false;
  const std::span<const uint8_t> last = it->buffer.Frame(false);
  for (Exclusive& range : exclusives_) {
    if (range.owner != source) continue;
    for (size_t i = range.first - 1; i < range.last; ++i) {
      if (Locked(i + 1, i + 1)) continue;
      held_[i] = safe_on_loss_[i] ? safe_value_[i] : last[i];
    }
    range.owner.reset();
    range.holds = true;
    locks_.push_back({.first = range.first,
                      .last = range.last,
                      .on_loss = range.on_loss,
                      .values = {held_.begin() + (range.first - 1),
                                 held_.begin() + range.last}});
  }
  sources_.erase(it);
  return true;
}

UniverseFrame UniverseMerge::LossFrame(const UniverseFrame& last) const {
  UniverseFrame frame = last;
  size_t extent = last.size;
  for (size_t i = 0; i < frame.data.size(); ++i) {
    if (merge_[i] == ChannelRange::Merge::kExclusive || Locked(i + 1, i + 1)) {
      frame.data[i] = held_[i];
    } else if (safe_on_loss_[i]) {
      frame.data[i] = safe_value_[i];
    } else {
      continue;
    }
    extent = std::max(extent, i + 1);
  }
  frame.size = config_.partial_dmx ? extent : frame.data.size();
  return frame;
}

bool UniverseMerge::Release(uint16_t first, uint16_t last) {
  return std::erase_if(locks_, [first, last](const LockedRange& lock) {
           return lock.first == first && lock.last == last;
         }) > 0;
}

bool UniverseMerge::Locked(size_t first, size_t last) const {
  return !locks_.empty() &&
         std::ranges::all_of(
             std::views::iota(first, last + 1), [this](size_t channel) {
               return std::ranges::any_of(
                   locks_, [channel](const LockedRange& lock) {
                     return lock.first <= channel && channel <= lock.last;
                   });
             });
}

const UniverseMerge::Source* UniverseMerge::Find(SourceId source) const {
  const auto it = std::ranges::find(sources_, source, &Source::id);
  return it != sources_.end() ? &*it : nullptr;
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
      switch (merge_[i]) {
        case ChannelRange::Merge::kHtp:
          frame.data[i] = std::max(frame.data[i], channels[i]);
          break;
        case ChannelRange::Merge::kLtp:
          if (s.written[i] > latest[i]) {
            latest[i] = s.written[i];
            frame.data[i] = channels[i];
          }
          break;
        case ChannelRange::Merge::kExclusive:
          break;  // below
      }
    }
  }
  // An exclusive range plays its owner whatever the owner's priority, else
  // the values it holds.
  for (const Exclusive& range : exclusives_) {
    const Source* owner = range.owner ? Find(*range.owner) : nullptr;
    const std::span<const uint8_t> values =
        owner != nullptr ? owner->buffer.Frame(false)
                         : std::span<const uint8_t>(held_);
    for (size_t i = range.first - 1; i < range.last; ++i) {
      frame.data[i] = values[i];
    }
    if (owner != nullptr && owner->buffer.extent() >= range.first) {
      extent = std::max<size_t>(
          extent, std::min<size_t>(range.last, owner->buffer.extent()));
    } else if (owner == nullptr && range.holds) {
      extent = std::max<size_t>(extent, range.last);
    }
  }
  for (const LockedRange& lock : locks_) {
    std::copy(held_.begin() + (lock.first - 1), held_.begin() + lock.last,
              frame.data.begin() + (lock.first - 1));
    extent = std::max<size_t>(extent, lock.last);
  }
  frame.size = config_.partial_dmx ? extent : frame.data.size();
  return frame;
}

}  // namespace wsc_server

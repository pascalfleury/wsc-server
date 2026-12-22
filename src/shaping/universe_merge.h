#ifndef WSC_SERVER_SRC_SHAPING_UNIVERSE_MERGE_H_
#define WSC_SERVER_SRC_SHAPING_UNIVERSE_MERGE_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "libwsc_server/value.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_buffer.h"

namespace wsc_server {

// How equal-priority sources share a universe (DATAPATH.org, D-22).
enum class Arbitration : uint8_t {
  kPriorityHtp,  // highest value per channel
  kPriorityLtp,  // latest write per channel
};

// What a channel range does when its sources are lost (D-23).
enum class RangeLoss : uint8_t {
  kHold,       // keep the last value
  kSafeValue,  // the range's safe value
};

std::string_view ToString(RangeLoss loss);  // as in the settings

// How one channel range of a DMX-family universe merges and what it does on
// loss (DATAPATH.org, "Channel ranges"). Ranges do not overlap; channels
// outside every range merge by the universe's arbitration and hold.
struct ChannelRange {
  enum class Merge : uint8_t {
    kHtp,        // priority, then highest value
    kLtp,        // priority, then latest write
    kExclusive,  // one owner: the highest priority, then the first
  };
  uint16_t first = 1;  // 1-based, inclusive
  uint16_t last = UniverseBuffer::kChannels;
  Merge merge = Merge::kHtp;
  RangeLoss on_loss = RangeLoss::kHold;
  std::vector<uint8_t> safe_value;  // kSafeValue: one value per channel

  friend bool operator==(const ChannelRange&, const ChannelRange&) = default;
};
using RangeTable = std::vector<ChannelRange>;

// An exclusive range whose owner was lost: it keeps its loss values, and
// writes to it are ignored, until an operator releases it.
struct LockedRange {
  uint16_t first;
  uint16_t last;
  RangeLoss on_loss;
  std::vector<uint8_t> values;  // its loss values, one per channel

  friend bool operator==(const LockedRange&, const LockedRange&) = default;
};

// The channels of a DMX-family universe to send, from channel 1.
struct UniverseFrame {
  std::array<uint8_t, UniverseBuffer::kChannels> data{};
  size_t size = 0;

  [[nodiscard]] std::span<const uint8_t> channels() const {
    return std::span(data).first(size);
  }
  friend bool operator==(const UniverseFrame&, const UniverseFrame&) = default;
};

// The sources of one DMX-family universe and their merge, channel range by
// channel range (D-23): in HTP and LTP ranges the sources at the highest
// priority win and share channels; an exclusive range plays its owner only.
// Each source has its own universe buffer (F-27). Not thread-safe: lives on
// its adapter's strand.
class UniverseMerge {
 public:
  struct Config {
    Arbitration arbitration = Arbitration::kPriorityHtp;  // outside ranges
    Live<size_t> max_sources = 8;
    bool partial_dmx = false;  // F-27
    RangeTable ranges;         // checked when saved (F-29)
    // Locked from the start, also where `ranges` has no exclusive range: the
    // settings that run may lack the table (a fallback).
    std::vector<LockedRange> locks = {};
  };

  explicit UniverseMerge(Config config);

  // Writes a slice for `source`, which now has `priority`. An empty slice
  // changes nothing. Fails with VALIDATION_FAILED when the slice leaves the
  // universe, and with CONFIG_ERROR when a new source would exceed
  // max_sources; nothing changes then.
  absl::Status Apply(SourceId source, uint8_t priority, uint16_t start_channel,
                     std::span<const uint8_t> values);

  // Drops the source; false when it had never written. The exclusive ranges
  // it owned apply their loss action and lock.
  bool Remove(SourceId source);

  // The frame after the last source is gone: `last` with every range's
  // loss action applied.
  [[nodiscard]] UniverseFrame LossFrame(const UniverseFrame& last) const;

  [[nodiscard]] const std::vector<LockedRange>& Locks() const { return locks_; }
  // Unlocks the locked range first..last, which keeps its values until a
  // source writes it; false when no such range is locked.
  bool Release(uint16_t first, uint16_t last);

  [[nodiscard]] bool empty() const { return sources_.empty(); }
  // The highest source priority; 0 when empty.
  [[nodiscard]] uint8_t priority() const;

  // The merge of the winning sources: all channels, or with partial_dmx
  // channels 1 up to the largest extent among them.
  [[nodiscard]] UniverseFrame Merged() const;

 private:
  struct Source {
    SourceId id;
    uint8_t priority;
    UniverseBuffer buffer;
    // Per channel, the write that set it (LTP); 0 = never written.
    std::array<uint64_t, UniverseBuffer::kChannels> written{};
  };

  struct Exclusive {
    uint16_t first;
    uint16_t last;
    RangeLoss on_loss;
    std::optional<SourceId> owner;
    uint8_t owner_priority = 0;
    bool holds = false;  // held_ has its loss values
  };

  [[nodiscard]] const Source* Find(SourceId source) const;
  // Whether all of the channels first..last are locked.
  [[nodiscard]] bool Locked(size_t first, size_t last) const;

  Config config_;
  std::vector<Source> sources_;  // few per universe: a scan beats a map
  uint64_t writes_ = 0;
  // The range table expanded per channel (index = channel - 1), so a merge
  // is one pass with one lookup per channel.
  std::array<ChannelRange::Merge, UniverseBuffer::kChannels> merge_{};
  std::array<bool, UniverseBuffer::kChannels> safe_on_loss_{};
  std::array<uint8_t, UniverseBuffer::kChannels> safe_value_{};
  // Exclusive channels while their range has no owner, and locked ones.
  std::array<uint8_t, UniverseBuffer::kChannels> held_{};
  std::vector<Exclusive> exclusives_;
  std::vector<LockedRange> locks_;  // few, mostly none
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_UNIVERSE_MERGE_H_

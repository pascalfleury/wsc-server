#ifndef WSC_SERVER_SRC_SHAPING_UNIVERSE_MERGE_H_
#define WSC_SERVER_SRC_SHAPING_UNIVERSE_MERGE_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "absl/status/status.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_buffer.h"

namespace wsc_server {

// How equal-priority sources share a universe (DATAPATH.org, D-22).
enum class Arbitration : uint8_t {
  kPriorityHtp,  // highest value per channel
  kPriorityLtp,  // latest write per channel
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

// The sources of one DMX-family universe and their merge: the sources at the
// highest priority win, and share channels by HTP or LTP. Each source has its
// own universe buffer (F-27). Not thread-safe: lives on its adapter's strand.
class UniverseMerge {
 public:
  struct Config {
    Arbitration arbitration = Arbitration::kPriorityHtp;
    size_t max_sources = 8;
    bool partial_dmx = false;  // F-27
  };

  explicit UniverseMerge(Config config) : config_(config) {}

  // Writes a slice for `source`, which now has `priority`. An empty slice
  // changes nothing. Fails with VALIDATION_FAILED when the slice leaves the
  // universe, and with CONFIG_ERROR when a new source would exceed
  // max_sources; nothing changes then.
  absl::Status Apply(SourceId source, uint8_t priority, uint16_t start_channel,
                     std::span<const uint8_t> values);

  // Drops the source; false when it had never written.
  bool Remove(SourceId source);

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

  Config config_;
  std::vector<Source> sources_;  // few per universe: a scan beats a map
  uint64_t writes_ = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_UNIVERSE_MERGE_H_

#ifndef WSC_SERVER_SRC_OUTPUTS_OSC_OSC_STREAMS_H_
#define WSC_SERVER_SRC_OUTPUTS_OSC_OSC_STREAMS_H_

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/container/btree_map.h"
#include "absl/status/status.h"
#include "absl/time/time.h"
#include "libwsc/address.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/metrics/metrics.h"
#include "src/osc/osc.h"
#include "src/outputs/datagram_sender.h"
#include "src/outputs/osc/osc_map.h"
#include "src/shaping/policy.h"
#include "src/shaping/source_id.h"
#include "src/shaping/stream_slot.h"

namespace wsc_server {

struct OscConfig {
  std::vector<OscMapping> map;  // the first entry that matches is used
  // Per parameter; the updates between two sends are coalesced.
  absl::Duration min_send_interval = absl::Milliseconds(10);
};

// The logic of the OSC output (ADAPTERS.org "OSC"), run by a StreamsAdapter:
// turns cues and parameters into OSC messages. Cues go out at once and in
// order; each parameter is a stream of its latest value. Not thread-safe:
// lives on the adapter's strand.
class OscStreams {
 public:
  using Config = OscConfig;
  static constexpr wsc::Protocol kProtocol = wsc::Protocol::kOsc;
  static constexpr std::string_view kName = "osc";
  static constexpr DeliveryModel kModel = DeliveryModel::kEvent;

  // Counts into `metrics` under /outputs/osc.
  OscStreams(Config config, DatagramSender& sender, Metrics& metrics);

  // Takes a CONTROL_CUE or CONTROL_PARAM; Tick() sends it.
  absl::Status Apply(SourceId source, const wsc::Packet& packet);

  // The source is lost: the parameters it owns apply their loss action.
  void Remove(SourceId source);

  // Sends what is due; returns when to call again.
  absl::Time Tick(absl::Time now);

 private:
  using KeyView = std::pair<Ipv4Endpoint, std::string_view>;
  struct Key {
    Ipv4Endpoint destination;
    std::string path;
    // NOLINTNEXTLINE(google-explicit-constructor): for the map's lookups
    operator KeyView() const { return {destination, path}; }
  };
  struct KeyLess {
    // NOLINTNEXTLINE(readability-identifier-naming): the containers' name
    using is_transparent = void;
    bool operator()(KeyView a, KeyView b) const { return a < b; }
  };
  struct Param {
    StreamSlot<osc::Argument> slot;
    // Exclusive parameters only: the source that writes it, and its
    // mapping's loss action.
    std::optional<SourceId> owner;
    const OscLoss* on_loss = nullptr;
  };
  struct Cue {
    Ipv4Endpoint destination;
    std::string path;
  };

  absl::Status ApplyCue(const Ipv4Endpoint& to, const wsc::ControlCue& cue,
                        const wsc::Segments& address);
  absl::Status ApplyParam(SourceId source, const Ipv4Endpoint& to,
                          const wsc::ControlParam& param,
                          const wsc::Segments& address);
  // The map's entry for a message, with the address's indices.
  struct Found {
    const OscMapping* mapping;
    AddressPattern::Indices indices;
  };
  [[nodiscard]] std::optional<Found> Find(
      const Ipv4Endpoint& to, const wsc::Segments& address,
      std::optional<wsc::CueAction> action) const;
  void Send(const Ipv4Endpoint& to, std::string_view path,
            const std::optional<osc::Argument>& argument);

  const Config config_;
  DatagramSender& sender_;
  absl::btree_map<Key, Param, KeyLess> params_;
  std::vector<Cue> cues_;  // until the next Tick()
  // Reused, so that steady traffic allocates nothing (N-01).
  std::string path_;
  std::vector<uint8_t> datagram_;
  const StreamCounters param_counters_;
  Counter& cues_sent_;
  Counter& send_errors_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_OSC_OSC_STREAMS_H_

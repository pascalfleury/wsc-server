#ifndef WSC_SERVER_SRC_OUTPUTS_SACN_SACN_STREAMS_H_
#define WSC_SERVER_SRC_OUTPUTS_SACN_SACN_STREAMS_H_

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <utility>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc_server/value.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"
#include "src/metrics/metrics.h"
#include "src/outputs/datagram_sender.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_merge.h"
#include "src/shaping/universe_stream.h"
#include "src/shaping/universe_streams.h"

namespace wsc_server {

struct SacnConfig {
  Uuid cid;  // SacnCid(); one per output (D-28)
  std::string source_name = "wsc-server";
  // 44 Hz at most, repeated at least every second (ADAPTERS.org); priority +
  // HTP merge, hold on loss (D-22, D-23).
  UniverseStreamConfig stream = {
      .limits = {.min_send_interval = absl::Seconds(1) / 44,
                 .keepalive_interval = absl::Seconds(1)},
      .merge = {},
      .loss_action = LossAction::kHold,
      .ranges = {}};
  // Streams at once; a held stream lives until a user ends it.
  Live<size_t> max_streams = 1024;
};

// The CID of an sACN output: name-based UUID of "sacn-output/<output id>" in
// the server ID namespace (D-28).
Uuid SacnCid(const Uuid& server_id, std::string_view output_id);

// The streams of one sACN output: per (destination, universe) the merge of
// its sources and a latest-value slot (UniverseStream, DATAPATH.org). Pure
// logic: the caller supplies the time and runs Tick(). Not thread-safe:
// lives on a strand.
class SacnStreams {
 public:
  using Config = SacnConfig;
  static constexpr std::string_view kName = "sacn";  // in metric paths
  static constexpr bool kSendsEvents = false;
  using Sender = DatagramSender;
  static constexpr std::array kProtocols = {wsc::Protocol::kSacn};
  static constexpr std::array kIfaces = {wsc::Iface::kUdp};

  static constexpr absl::Duration kAnnounceInterval = absl::Seconds(10);

  // Counts into `metrics` under /outputs/sacn (CONFIG.org, "Metrics").
  SacnStreams(SacnConfig config, DatagramSender& sender, Metrics& metrics)
      : config_(std::move(config)),
        sender_(sender),
        send_errors_(metrics.At({"outputs", "sacn", "send_errors"})),
        streams_(config_.stream, std::string(kName), metrics,
                 config_.max_streams) {}

  // Applies a STREAM_CHANNELS packet with an sACN Transport Descriptor from
  // `source`. Failures carry a WSC error code (VALIDATION_FAILED, or
  // CONFIG_ERROR when the universe has too many sources).
  absl::Status Apply(SourceId source, const wsc::Packet& packet);

  // Takes the source out of every stream; a stream released by its loss
  // action sends stream termination and is dropped (D-23).
  void Remove(SourceId source);

  // Each stream, for its locked ranges (D-23).
  std::vector<UniverseStream*> Universes() { return streams_.Universes(); }

  // Sends every stream that is due, and every kAnnounceInterval the list of the
  // universes sent by multicast (E1.31 section 4.3); returns the next deadline
  // (InfiniteFuture when no stream will be due).
  absl::Time Tick(absl::Time now);

  [[nodiscard]] size_t stream_count() const { return streams_.size(); }

 private:
  struct Key {
    Ipv4Endpoint destination;
    uint16_t universe;

    friend bool operator==(const Key&, const Key&) = default;
    template <typename H>
    friend H AbslHashValue(H h, const Key& k) {
      return H::combine(std::move(h), k.destination, k.universe);
    }
  };
  struct State {
    UniverseFrame last_sent;  // repeated in the termination packets
    uint8_t sequence = 0;
  };

  void Send(const Key& key, const UniverseStream& universe, State& state,
            const UniverseFrame& frame, uint8_t options);
  // E1.31 section 6.2.6: three packets with Stream_Terminated set.
  void Terminate(const Key& key, const UniverseStream& universe, State& state);
  // Announces the universes when that is due; returns the next deadline.
  absl::Time Announce(absl::Time now);
  void SendDatagram(const Ipv4Endpoint& to, uint16_t universe,
                    const absl::StatusOr<size_t>& size);

  SacnConfig config_;
  DatagramSender& sender_;
  Counter& send_errors_;
  UniverseStreams<Key, State> streams_;
  absl::Time announce_at_ = absl::InfiniteFuture();  // while there are streams
  // Encode scratch.
  std::array<uint8_t,
             std::max(e131::kMaxPacketSize, e131::kMaxDiscoveryPacketSize)>
      packet_{};
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_SACN_SACN_STREAMS_H_

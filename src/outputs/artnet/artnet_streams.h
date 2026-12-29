#ifndef WSC_SERVER_SRC_OUTPUTS_ARTNET_ARTNET_STREAMS_H_
#define WSC_SERVER_SRC_OUTPUTS_ARTNET_ARTNET_STREAMS_H_

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/time/time.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc_server/value.h"
#include "src/artnet/artnet.h"
#include "src/metrics/metrics.h"
#include "src/midi/midi.h"
#include "src/outputs/datagram_sender.h"
#include "src/outputs/device_table.h"
#include "src/platform/ip_address.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_map.h"
#include "src/shaping/universe_merge.h"
#include "src/shaping/universe_stream.h"
#include "src/shaping/universe_streams.h"

namespace wsc_server {

// How long a node may be silent when it is polled every `poll_interval`.
constexpr absl::Duration NodeTimeout(absl::Duration poll_interval) {
  return 2 * poll_interval + absl::Milliseconds(500);
}

struct ArtNetConfig {
  UniverseStreamConfig stream = {};
  // The WSC universes that go out under another number.
  UniverseMap send_as = {};
  // Broadcast an ArtSync after each round of ArtDmx, so that nodes in sync
  // mode output all universes of the round together.
  bool sync = false;
  // Art-Net 4 to the letter (D-38): MC packets go by unicast to the nodes
  // whose ArtPollReply subscribes to the universe, and nowhere when none
  // does. Otherwise they are broadcast, as QLC+ does.
  bool strict = false;
  // The directed broadcast address of each interface (port 6454): where
  // ArtSync and, unless strict, MC packets go.
  std::vector<Ipv4Endpoint> broadcast;
  // Called with true when the first stream starts and with false when the
  // last one ends: the Art-Net listener polls only in between, as QLC+ does.
  std::function<void(bool active)> on_active;
  // Streams at once; a held stream lives until a user ends it.
  Live<size_t> max_streams = 1024;
  // Nodes heard from at once: anybody on the network can send ArtPollReply,
  // so one more is left out until another falls silent.
  Live<size_t> max_nodes = 1024;
  // How often the listener polls: a node that is silent for NodeTimeout() of
  // it is gone.
  Live<absl::Duration> poll_interval = absl::Milliseconds(2500);
  // Lists the nodes heard from (DISCOVER); null: nobody asks. Must outlive
  // the streams.
  DeviceTable* devices = nullptr;
};

// The streams of one Art-Net output: per (destination, Port-Address) the
// merge of its sources and a latest-value slot (UniverseStream,
// DATAPATH.org). The WSC universe is the 15-bit Port-Address, unless
// `send_as` has another. Timecode goes out as it comes, and is never repeated:
// one that stopped must look so. Pure logic: the caller supplies the time and
// runs Tick(). Not thread-safe: lives on a strand.
class ArtNetStreams {
 public:
  using Config = ArtNetConfig;
  static constexpr std::string_view kName = "artnet";  // in metric paths
  static constexpr bool kSendsEvents = false;
  using Sender = DatagramSender;
  static constexpr std::array kProtocols = {wsc::Protocol::kArtNet};
  static constexpr std::array kIfaces = {wsc::Iface::kUdp};

  // Counts into `metrics` under /outputs/artnet (CONFIG.org, "Metrics").
  ArtNetStreams(ArtNetConfig config, DatagramSender& sender, Metrics& metrics)
      : config_(std::move(config)),
        sender_(sender),
        send_errors_(metrics.At({"outputs", "artnet", "send_errors"})),
        timecode_sent_(metrics.At({"outputs", "artnet", "timecode", "sent"})),
        streams_(config_.stream, std::string(kName), metrics,
                 config_.max_streams) {}

  // Applies a STREAM_CHANNELS or STREAM_TIMECODE packet with an Art-Net
  // Transport Descriptor from `source`. Failures carry a WSC error code
  // (VALIDATION_FAILED, or CONFIG_ERROR when the universe has too many sources,
  // or another one sends timecode there).
  absl::Status Apply(SourceId source, const wsc::Packet& packet);

  // Takes the source out of every stream, and its timecode stops; a stream
  // released by its loss action stops (Art-Net has no stream termination).
  void Remove(SourceId source);

  // Each stream, for its locked ranges (D-23).
  std::vector<UniverseStream*> Universes() { return streams_.Universes(); }

  // From now on; see ArtNetConfig::broadcast.
  void SetBroadcast(std::vector<Ipv4Endpoint> broadcast) {
    config_.broadcast = std::move(broadcast);
  }

  // Records a node from its ArtPollReply, received at `now`; Tick() forgets it
  // when it falls silent.
  void OnPollReply(const artnet::Node& node, absl::Time now);

  // Sends every stream that is due, then the ArtSync if configured; returns
  // the next deadline (InfiniteFuture when no stream will be due and no node
  // is known).
  absl::Time Tick(absl::Time now);

  [[nodiscard]] size_t stream_count() const { return streams_.size(); }

 private:
  struct Key {
    std::optional<Ipv4Endpoint> destination;  // none: MC, see SendToAll
    uint16_t port_address;                    // on the network

    friend bool operator==(const Key&, const Key&) = default;
    template <typename H>
    friend H AbslHashValue(H h, const Key& k) {
      return H::combine(std::move(h), k.destination, k.port_address);
    }
  };
  // A destination; none: MC, every broadcast address.
  using Destination = std::optional<Ipv4Endpoint>;
  // The timecode of one destination.
  struct Clock {
    SourceId owner;  // the first that sends it, until it is lost
    midi::Timecode time;
    bool waiting;  // `time` is not sent yet
  };
  struct NodeKey {
    Ipv4Address ip;
    uint8_t bind_index;

    friend bool operator==(const NodeKey&, const NodeKey&) = default;
    template <typename H>
    friend H AbslHashValue(H h, const NodeKey& k) {
      return H::combine(std::move(h), k.ip, k.bind_index);
    }
  };
  struct NodeState {
    std::vector<uint16_t> port_addresses;
    absl::Time last_seen;
    // Of the interval when it answered: the next poll may still wait as long.
    absl::Duration timeout;
  };
  // The sequence number of the last packet sent; 0 before the first.
  using Sequence = uint8_t;

  absl::Status ApplyTimecode(SourceId source, const Destination& to,
                             const wsc::StreamTimecode& time);
  void SendTimecode();
  // Calls on_active when the output starts or stops having streams.
  void UpdateActive();
  // Returns when the next one may have to be forgotten.
  absl::Time ForgetSilentNodes(absl::Time now);
  // Returns whether anything was sent.
  bool SendFrame(const Key& key, Sequence& sequence,
                 std::span<const uint8_t> slots);
  // An MC packet: to the subscribers of `port_address` when strict, else to
  // every broadcast address. Returns whether anything was sent.
  bool SendToAll(std::span<const uint8_t> datagram, uint16_t port_address);
  void Send(const Ipv4Endpoint& to, std::span<const uint8_t> datagram,
            std::string_view what);

  ArtNetConfig config_;
  DatagramSender& sender_;
  Counter& send_errors_;
  Counter& timecode_sent_;
  UniverseStreams<Key, Sequence> streams_;
  absl::flat_hash_map<Destination, Clock> clocks_;
  absl::flat_hash_map<NodeKey, NodeState> nodes_;
  bool active_ = false;
  std::array<uint8_t, artnet::kMaxDmxPacketSize> packet_{};  // encode scratch
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_ARTNET_ARTNET_STREAMS_H_

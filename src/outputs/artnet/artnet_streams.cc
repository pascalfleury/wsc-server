#include "src/outputs/artnet/artnet_streams.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <tuple>
#include <variant>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/container/flat_hash_map.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "src/artnet/artnet.h"
#include "src/common/host_port.h"

namespace wsc_server {

using wsc::Invalid;

namespace {

constexpr uint8_t kDefaultPriority = 100;  // as sACN's, for the merge

}  // namespace

absl::Status ArtNetStreams::Apply(SourceId source, const wsc::Packet& packet) {
  const auto* channels = std::get_if<wsc::StreamChannels>(&packet.body);
  if (channels == nullptr || !packet.transport) {
    return Invalid("Art-Net carries only STREAM_CHANNELS with a transport");
  }
  const wsc::TransportDescriptor& td = *packet.transport;
  if (channels->universe > artnet::kMaxPortAddress) {
    return Invalid(absl::StrCat("Art-Net universe ", channels->universe,
                                " is not in 0-", artnet::kMaxPortAddress));
  }

  Key key{.destination = {}, .port_address = channels->universe};
  if ((packet.header.flags & wsc::flags::kMulticast) != 0) {
    key.destination = std::nullopt;
  } else if (td.addr_type == wsc::AddrType::kIpv4) {
    key.destination = EndpointOf(td.addr_data, artnet::kPort);
  } else {
    return Invalid("Art-Net needs an IPv4 address or the MC flag");
  }

  const uint8_t priority = wsc::PriorityOf(td).value_or(kDefaultPriority);

  auto it = streams_.find(key);
  const bool inserted = it == streams_.end();
  if (inserted && streams_.size() >= config_.max_streams) {
    return wsc::Error(wsc::ErrorCode::kConfigError,
                      absl::StrCat("already ", config_.max_streams,
                                   " streams (/limits/streams)"));
  }
  if (inserted) {
    it = streams_
             .try_emplace(key, config_.stream, key.port_address,
                          CountersFor(key))
             .first;
  }
  if (absl::Status status = it->second.universe.Apply(
          source, priority, channels->start_channel, channels->values);
      !status.ok()) {
    if (inserted) streams_.erase(it);  // no stream for a rejected first slice
    return status;
  }
  UpdateActive();
  return absl::OkStatus();
}

void ArtNetStreams::Remove(SourceId source) {
  absl::erase_if(streams_, [&](auto& entry) {
    return entry.second.universe.Remove(source) ==
           UniverseStream::Removal::kReleased;
  });
  UpdateActive();
}

void ArtNetStreams::UpdateActive() {
  if (active_ == !streams_.empty()) return;
  active_ = !active_;
  if (config_.on_active) config_.on_active(active_);
}

void ArtNetStreams::OnPollReply(const artnet::Node& node, absl::Time now) {
  const NodeKey key{.ip = node.ip, .bind_index = node.bind_index};
  if (!nodes_.contains(key) && nodes_.size() >= config_.max_nodes) {
    ForgetSilentNodes(now);
  }
  if (!nodes_.contains(key) && nodes_.size() >= config_.max_nodes) {
    LOG_EVERY_N_SEC(WARNING, 60)
        << "Art-Net: " << config_.max_nodes << " nodes heard already; "
        << Dotted(node.ip) << " is left out (/limits/artnet_nodes)";
    return;
  }
  nodes_.insert_or_assign(
      key, NodeState{.port_addresses = node.port_addresses, .last_seen = now});
}

std::vector<ArtNetStreams::SeenNode> ArtNetStreams::Nodes(
    absl::Time now) const {
  std::vector<SeenNode> nodes;
  for (const auto& [key, state] : nodes_) {
    if (now - state.last_seen > kNodeTimeout) continue;
    nodes.push_back({.node = {.ip = key.ip,
                              .bind_index = key.bind_index,
                              .port_addresses = state.port_addresses},
                     .last_seen = state.last_seen});
  }
  absl::c_sort(nodes, [](const SeenNode& a, const SeenNode& b) {
    return std::tie(a.node.ip, a.node.bind_index) <
           std::tie(b.node.ip, b.node.bind_index);
  });
  return nodes;
}

void ArtNetStreams::ForgetSilentNodes(absl::Time now) {
  absl::erase_if(nodes_, [&](const auto& entry) {
    return now - entry.second.last_seen > kNodeTimeout;
  });
}

absl::Time ArtNetStreams::Tick(absl::Time now) {
  ForgetSilentNodes(now);
  absl::Time next = absl::InfiniteFuture();
  bool sent = false;
  for (auto& [key, stream] : streams_) {
    if (const UniverseFrame* frame = stream.universe.Poll(now)) {
      // 1-255; 0 would turn the receiver's reordering off.
      stream.sequence = static_cast<uint8_t>(stream.sequence % 255 + 1);
      const absl::StatusOr<size_t> size =
          artnet::EncodeDmx({.sequence = stream.sequence,
                             .port_address = key.port_address,
                             .slots = frame->channels()},
                            packet_);
      if (!size.ok()) {
        send_errors_.Add();
        LOG_EVERY_N_SEC(WARNING, 5)
            << "Art-Net universe " << key.port_address << ": " << size.status();
      } else if (!key.destination) {
        sent |= SendToAll(std::span(packet_).first(*size), key.port_address);
      } else {
        Send(*key.destination, std::span(packet_).first(*size),
             key.port_address);
        sent = true;
      }
    }
    next = std::min(next, stream.universe.NextDeadline());
  }
  if (sent && config_.sync) {
    std::array<uint8_t, artnet::kSyncPacketSize> sync{};
    if (artnet::EncodeSync(sync).ok()) {
      for (const Ipv4Endpoint& to : config_.broadcast) Send(to, sync, 0);
    }
  }
  return next;
}

bool ArtNetStreams::SendToAll(std::span<const uint8_t> datagram,
                              uint16_t port_address) {
  bool sent = false;
  if (!config_.strict) {
    for (const Ipv4Endpoint& to : config_.broadcast) {
      Send(to, datagram, port_address);
      sent = true;
    }
    return sent;
  }
  for (const auto& [key, node] : nodes_) {
    if (absl::c_linear_search(node.port_addresses, port_address)) {
      Send({.address = key.ip, .port = artnet::kPort}, datagram, port_address);
      sent = true;
    }
  }
  return sent;
}

void ArtNetStreams::Send(const Ipv4Endpoint& to,
                         std::span<const uint8_t> datagram,
                         uint16_t port_address) {
  if (const absl::Status status = sender_.Send(to, datagram); !status.ok()) {
    send_errors_.Add();
    LOG_EVERY_N_SEC(WARNING, 5)
        << "Art-Net universe " << port_address << ": " << status;
  }
}

std::vector<NamedStream> ArtNetStreams::Named() {
  std::vector<NamedStream> named;
  for (auto& [key, stream] : streams_) {
    named.push_back(
        {.where = key.destination ? ToString(*key.destination) : "all",
         .universe = key.port_address,
         .stream = &stream.universe});
  }
  return named;
}

StreamCounters ArtNetStreams::CountersFor(const Key& key) {
  return metrics_.Stream({"outputs", std::string(kName), "streams"},
                         {key.destination ? ToString(*key.destination) : "all",
                          absl::StrCat(key.port_address)});
}

}  // namespace wsc_server

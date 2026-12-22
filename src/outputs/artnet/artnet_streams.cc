#include "src/outputs/artnet/artnet_streams.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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
#include "src/common/config_error.h"
#include "src/common/host_port.h"
#include "src/outputs/device_table.h"

namespace wsc_server {

using wsc::Invalid;

namespace {

using config::Json;

constexpr uint8_t kDefaultPriority = 100;  // as sACN's, for the merge

// Of a node in the device table.
std::string DeviceId(const std::array<uint8_t, 4>& ip, uint8_t bind_index) {
  return absl::StrCat(Dotted(ip), "/", bind_index);
}

DeviceTable::Device ToDevice(const artnet::Node& node) {
  Json ports = Json::array();
  for (const artnet::NodePort& port : node.ports) {
    Json entry = {{"port", port.number}};
    if (port.output) entry["output"] = *port.output;
    if (port.input) entry["input"] = *port.input;
    ports.push_back(std::move(entry));
  }
  Json details = {{"short_name", node.short_name},
                  {"ports", std::move(ports)},
                  {"rdm", node.rdm},
                  {"firmware", node.firmware},
                  {"oem", std::format("{:04x}", node.oem)},
                  {"esta", std::format("{:04x}", node.esta)}};
  const auto& mac = node.mac;
  if (mac != std::array<uint8_t, 6>{}) {
    details["mac"] =
        std::format("{:02x}:{:02x}:{:02x}:{:02x}:{:02x}:{:02x}", mac[0], mac[1],
                    mac[2], mac[3], mac[4], mac[5]);
  }
  return {.id = DeviceId(node.ip, node.bind_index),
          .name = node.long_name.empty() ? node.short_name : node.long_name,
          .address = {{"ip", Dotted(node.ip)}, {"bind_index", node.bind_index}},
          .details = std::move(details)};
}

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
  if (inserted && streams_.size() >= config_.max_streams.Get()) {
    return wsc::Error(wsc::ErrorCode::kConfigError,
                      absl::StrCat("already ", config_.max_streams.Get(),
                                   " streams (/limits/streams)"));
  }
  if (inserted) {
    it = streams_
             .try_emplace(key, config_.stream,
                          StreamName{.output = std::string(kName),
                                     .where = key.destination
                                                  ? ToString(*key.destination)
                                                  : "all",
                                     .universe = key.port_address},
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
  if (!nodes_.contains(key) && nodes_.size() >= config_.max_nodes.Get()) {
    ForgetSilentNodes(now);
  }
  if (!nodes_.contains(key) && nodes_.size() >= config_.max_nodes.Get()) {
    LOG_EVERY_N_SEC(WARNING, 60)
        << "Art-Net: " << config_.max_nodes.Get() << " nodes heard already; "
        << Dotted(node.ip) << " is left out (/limits/artnet_nodes)";
    return;
  }
  nodes_.insert_or_assign(
      key, NodeState{.port_addresses = node.port_addresses,
                     .last_seen = now,
                     .timeout = NodeTimeout(config_.poll_interval.Get())});
  if (config_.devices != nullptr) config_.devices->Put(ToDevice(node));
}

absl::Time ArtNetStreams::ForgetSilentNodes(absl::Time now) {
  absl::Time next = absl::InfiniteFuture();
  absl::erase_if(nodes_, [&](const auto& entry) {
    const auto& [key, node] = entry;
    if (now - node.last_seen > node.timeout) {
      if (config_.devices != nullptr) {
        config_.devices->Remove(DeviceId(key.ip, key.bind_index));
      }
      return true;
    }
    next =
        std::min(next, node.last_seen + node.timeout + absl::Milliseconds(1));
    return false;
  });
  return next;
}

absl::Time ArtNetStreams::Tick(absl::Time now) {
  absl::Time next = ForgetSilentNodes(now);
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

std::vector<UniverseStream*> ArtNetStreams::Universes() {
  std::vector<UniverseStream*> universes;
  universes.reserve(streams_.size());
  for (auto& [key, stream] : streams_) universes.push_back(&stream.universe);
  return universes;
}

StreamCounters ArtNetStreams::CountersFor(const Key& key) {
  return metrics_.Stream({"outputs", std::string(kName), "streams"},
                         {key.destination ? ToString(*key.destination) : "all",
                          absl::StrCat(key.port_address)});
}

}  // namespace wsc_server

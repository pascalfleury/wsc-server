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
#include "libwsc/status_macros.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "src/artnet/artnet.h"
#include "src/common/config_error.h"
#include "src/common/host_port.h"
#include "src/midi/midi.h"
#include "src/outputs/device_table.h"
#include "src/outputs/timecode.h"
#include "src/platform/ip_address.h"
#include "src/shaping/universe_buffer.h"
#include "src/shaping/universe_stream.h"

namespace wsc_server {

using wsc::Invalid;

namespace {

using config::Json;

// Art-Net has nothing that says a stream has ended.
constexpr auto kNothing = [](const auto&...) {};

// Of a node in the device table.
std::string DeviceId(const Ipv4Address& ip, uint8_t bind_index) {
  return absl::StrCat(ToString(ip), "/", bind_index);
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
  return {
      .id = DeviceId(node.ip, node.bind_index),
      .name = node.long_name.empty() ? node.short_name : node.long_name,
      .address = {{"ip", ToString(node.ip)}, {"bind_index", node.bind_index}},
      .details = std::move(details)};
}

// Art-Net took the numbers of the rates from MTC.
artnet::Timecode ToArtNet(const midi::Timecode& time) {
  return {.hours = time.hours,
          .minutes = time.minutes,
          .seconds = time.seconds,
          .frames = time.frames,
          .rate = static_cast<artnet::Timecode::Rate>(time.rate)};
}

}  // namespace

absl::Status ArtNetStreams::Apply(SourceId source, const wsc::Packet& packet) {
  const auto* channels = std::get_if<wsc::StreamChannels>(&packet.body);
  const auto* time = std::get_if<wsc::StreamTimecode>(&packet.body);
  if ((channels == nullptr && time == nullptr) || !packet.transport) {
    return Invalid(
        "Art-Net carries only STREAM_CHANNELS and STREAM_TIMECODE with a "
        "transport");
  }
  const wsc::TransportDescriptor& td = *packet.transport;
  Destination to;
  if ((packet.header.flags & wsc::flags::kMulticast) == 0) {
    if (td.addr_type != wsc::AddrType::kIpv4) {
      return Invalid("Art-Net needs an IPv4 address or the MC flag");
    }
    to = EndpointOf(td.addr_data, artnet::kPort);
  }
  if (time != nullptr) return ApplyTimecode(source, to, *time);

  if (channels->universe > artnet::kMaxPortAddress) {
    return Invalid(absl::StrCat("Art-Net universe ", channels->universe,
                                " is not in 0-", artnet::kMaxPortAddress));
  }
  const uint16_t universe = channels->universe;
  const absl::StatusOr<uint16_t> port_address = config_.send_as.Of(universe);
  if (!port_address.ok()) return port_address.status();
  const Key key{.destination = to, .port_address = *port_address};
  const uint8_t priority = wsc::PriorityOf(td).value_or(kDefaultPriority);

  RETURN_IF_ERROR(streams_.Apply(key, source, priority, *channels, [&] {
    const std::string where =
        key.destination ? ToString(*key.destination) : "all";
    return decltype(streams_)::Start{
        .name = {.output = {}, .where = where, .universe = universe},
        .instance = where,
        .state = 0};
  }));
  UpdateActive();
  return absl::OkStatus();
}

absl::Status ArtNetStreams::ApplyTimecode(SourceId source,
                                          const Destination& to,
                                          const wsc::StreamTimecode& time) {
  const absl::StatusOr<midi::Timecode> now = ToMtc(time);
  if (!now.ok()) return now.status();
  const auto it = clocks_.find(to);
  if (it == clocks_.end()) {
    // A client chooses the destinations.
    if (clocks_.size() >= config_.max_streams.Get()) {
      return wsc::Error(wsc::ErrorCode::kConfigError,
                        absl::StrCat("timecode goes to ", clocks_.size(),
                                     " addresses already (/limits/streams)"));
    }
    clocks_.emplace(to, Clock{.owner = source, .time = *now, .waiting = true});
    return absl::OkStatus();
  }
  Clock& clock = it->second;
  if (clock.owner != source) {
    return wsc::Error(wsc::ErrorCode::kConfigError,
                      "another source sends timecode to this address");
  }
  if (clock.time != *now) {  // else it stands still
    clock.time = *now;
    clock.waiting = true;
  }
  return absl::OkStatus();
}

void ArtNetStreams::SendTimecode() {
  for (auto& [to, clock] : clocks_) {
    if (!std::exchange(clock.waiting, false)) continue;
    std::array<uint8_t, artnet::kTimecodeSize> packet{};
    // Cannot fail: the packet has its size.
    artnet::EncodeTimecode(ToArtNet(clock.time), packet).IgnoreError();
    if (to) {
      Send(*to, packet, "timecode");
    } else {  // in strict mode too: no node subscribes to timecode
      for (const Ipv4Endpoint& all : config_.broadcast) {
        Send(all, packet, "timecode");
      }
    }
    timecode_sent_.Add();
  }
}

void ArtNetStreams::Remove(SourceId source) {
  absl::erase_if(clocks_, [source](const auto& entry) {
    return entry.second.owner == source;
  });
  streams_.Remove(source, kNothing);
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
        << ToString(node.ip) << " is left out (/limits/artnet_nodes)";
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
  SendTimecode();
  bool sent = false;
  // First: a silent node gets nothing more.
  const absl::Time forget = ForgetSilentNodes(now);
  const absl::Time send = streams_.Poll(
      now,
      [&](const Key& key, const UniverseStream& universe, Sequence& sequence,
          const UniverseFrame& frame) {
        sent |= SendFrame(key, sequence, universe.ChannelsOf(frame));
      },
      kNothing);
  UpdateActive();
  if (sent && config_.sync) {
    std::array<uint8_t, artnet::kSyncPacketSize> sync{};
    if (artnet::EncodeSync(sync).ok()) {
      for (const Ipv4Endpoint& to : config_.broadcast) {
        Send(to, sync, "ArtSync");
      }
    }
  }
  return std::min(forget, send);
}

bool ArtNetStreams::SendFrame(const Key& key, Sequence& sequence,
                              std::span<const uint8_t> slots) {
  // 1-255; 0 would turn the receiver's reordering off.
  sequence = static_cast<uint8_t>(sequence % 255 + 1);
  const absl::StatusOr<size_t> size = artnet::EncodeDmx(
      {.sequence = sequence, .port_address = key.port_address, .slots = slots},
      packet_);
  if (!size.ok()) {
    send_errors_.Add();
    LOG_EVERY_N_SEC(WARNING, 5)
        << "Art-Net universe " << key.port_address << ": " << size.status();
    return false;
  }
  const std::span<const uint8_t> packet = std::span(packet_).first(*size);
  if (!key.destination) return SendToAll(packet, key.port_address);
  Send(*key.destination, packet, "levels");
  return true;
}

bool ArtNetStreams::SendToAll(std::span<const uint8_t> datagram,
                              uint16_t port_address) {
  bool sent = false;
  if (!config_.strict) {
    for (const Ipv4Endpoint& to : config_.broadcast) {
      Send(to, datagram, "levels");
      sent = true;
    }
    return sent;
  }
  for (const auto& [key, node] : nodes_) {
    if (absl::c_linear_search(node.port_addresses, port_address)) {
      Send({.address = key.ip, .port = artnet::kPort}, datagram, "levels");
      sent = true;
    }
  }
  return sent;
}

void ArtNetStreams::Send(const Ipv4Endpoint& to,
                         std::span<const uint8_t> datagram,
                         std::string_view what) {
  if (const absl::Status status = sender_.Send(to, datagram); !status.ok()) {
    send_errors_.Add();
    LOG_EVERY_N_SEC(WARNING, 5)
        << "Art-Net " << what << " to " << ToString(to) << ": " << status;
  }
}

}  // namespace wsc_server

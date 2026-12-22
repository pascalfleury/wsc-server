#include "src/outputs/dmx512/dmx512_streams.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/usb_dmx/api/dmx_ports.h"
#include "src/usb_dmx/api/usb_id.h"

namespace wsc_server {

using wsc::Invalid;

namespace {

constexpr uint8_t kDefaultPriority = 100;  // as sACN's default

// Where a packet goes: the ports of its universe, narrowed by its address,
// at its priority.
struct Target {
  usb_dmx::PortSelector ports;
  uint8_t priority = kDefaultPriority;
};

absl::StatusOr<Target> TargetOf(const wsc::Packet& packet) {
  const absl::StatusOr<usb_dmx::PortSelector> ports = PortsOf(packet);
  if (!ports.ok()) return ports.status();
  // PortsOf() fails without a transport.
  const std::optional<uint8_t> priority =
      packet.transport ? wsc::PriorityOf(*packet.transport) : std::nullopt;
  return Target{.ports = *ports,
                .priority = priority.value_or(kDefaultPriority)};
}

}  // namespace

absl::StatusOr<usb_dmx::PortSelector> PortsOf(const wsc::Packet& packet) {
  const auto* channels = std::get_if<wsc::StreamChannels>(&packet.body);
  if (channels == nullptr || !packet.transport) {
    return Invalid("DMX512 carries only STREAM_CHANNELS with a transport");
  }
  const wsc::TransportDescriptor& td = *packet.transport;
  usb_dmx::PortSelector selector{.usb = std::nullopt,
                                 .serial = std::nullopt,
                                 .universe = channels->universe};
  const std::span<const uint8_t> a = td.addr_data;
  if (td.addr_type == wsc::AddrType::kUsb) {  // [u16 vendor][u16 product]
    selector.usb =
        usb_dmx::UsbId{.vendor = static_cast<uint16_t>((a[0] << 8) | a[1]),
                       .product = static_cast<uint16_t>((a[2] << 8) | a[3])};
  } else if (td.addr_type == wsc::AddrType::kSerial) {  // [u8 port index]
    selector.serial = a[0];
  } else if (td.addr_type != wsc::AddrType::kNone) {
    return Invalid("DMX512 takes a USB, SERIAL or no address");
  }
  return selector;
}

bool Dmx512Streams::Reaches(const usb_dmx::DmxPortDirectory& ports,
                            const wsc::Packet& packet) {
  const absl::StatusOr<Target> target = TargetOf(packet);
  return !target.ok() || !ports.Find(target->ports).empty();
}

std::vector<UniverseStream*> Dmx512Streams::Universes() {
  std::vector<UniverseStream*> universes;
  universes.reserve(streams_.size());
  for (auto& [id, stream] : streams_) universes.push_back(&stream.universe);
  return universes;
}

void Dmx512Streams::Remove(SourceId source) {
  std::erase_if(streams_, [&](auto& entry) {
    Stream& stream = entry.second;
    if (stream.universe.Remove(source) != UniverseStream::Removal::kReleased) {
      return false;
    }
    stream.port->Release();
    return true;
  });
}

absl::Status Dmx512Streams::Apply(SourceId source, const wsc::Packet& packet) {
  const absl::StatusOr<Target> target = TargetOf(packet);
  if (!target.ok()) return target.status();
  const auto& channels = std::get<wsc::StreamChannels>(packet.body);

  const std::vector<std::shared_ptr<usb_dmx::DmxPort>> ports =
      ports_.Find(target->ports);
  if (ports.empty()) {
    return wsc::Error(
        wsc::ErrorCode::kNoRoute,
        absl::StrCat("no USB DMX port plays universe ", channels.universe));
  }
  bool online = false;
  for (const std::shared_ptr<usb_dmx::DmxPort>& port : ports) {
    online = online || port->online();
    auto it = streams_.find(port->id());
    const bool inserted = it == streams_.end();
    if (inserted) {
      const StreamCounters counters = metrics_.Stream(
          {"outputs", "dmx512", "streams"},
          {absl::StrCat(port->id()), absl::StrCat(channels.universe)});
      it = streams_
               .try_emplace(port->id(),
                            Stream{.port = port,
                                   .universe = UniverseStream(
                                       config_,
                                       {.output = std::string(kName),
                                        .where = "all",
                                        .universe = channels.universe},
                                       counters)})
               .first;
    }
    if (absl::Status status = it->second.universe.Apply(
            source, target->priority, channels.start_channel, channels.values);
        !status.ok()) {
      if (inserted) streams_.erase(it);
      return status;
    }
  }
  if (!online) {  // applied anyway: the latest levels go out on replug
    return wsc::Error(wsc::ErrorCode::kNoRoute,
                      absl::StrCat("the USB DMX port(s) of universe ",
                                   channels.universe, " are unplugged"));
  }
  return absl::OkStatus();
}

absl::Time Dmx512Streams::Tick(absl::Time now) {
  absl::Time next = absl::InfiniteFuture();
  for (auto& [id, stream] : streams_) {
    if (const UniverseFrame* frame = stream.universe.Poll(now)) {
      // An unplugged port keeps its frame for the replug; nothing to do here.
      (void)stream.port->Send(frame->channels());
    }
    next = std::min(next, stream.universe.NextDeadline());
  }
  return next;
}

}  // namespace wsc_server

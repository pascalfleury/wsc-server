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
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/outputs/packet_ports.h"
#include "src/shaping/universe_buffer.h"
#include "src/shaping/universe_stream.h"
#include "src/usb_dmx/api/dmx_ports.h"

namespace wsc_server {

namespace {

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

// A port whose stream has ended is given back.
constexpr auto kGiveBack =
    [](uint32_t /*id*/, const UniverseStream& /*universe*/,
       const std::shared_ptr<usb_dmx::DmxPort>& port) { port->Release(); };

}  // namespace

bool Dmx512Streams::Reaches(const usb_dmx::DmxPortDirectory& ports,
                            const wsc::Packet& packet) {
  const absl::StatusOr<Target> target = TargetOf(packet);
  return !target.ok() || !ports.Find(target->ports).empty();
}

void Dmx512Streams::Remove(SourceId source) {
  streams_.Remove(source, kGiveBack);
}

absl::Status Dmx512Streams::Apply(SourceId source, const wsc::Packet& packet) {
  const absl::StatusOr<Target> target = TargetOf(packet);
  if (!target.ok()) return target.status();
  if ((packet.header.flags & wsc::flags::kMulticast) != 0) {  // F-17
    LOG_EVERY_N_SEC(WARNING, 5) << "DMX512 has no multicast, sent to the USB "
                                   "ports of the universe instead";
  }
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
    if (absl::Status status =
            streams_.Apply(port->id(), source, target->priority, channels,
                           [&]() -> Streams::Start {
                             return {.name = {.output = {},
                                              .where = "all",
                                              .universe = channels.universe},
                                     .instance = absl::StrCat(port->id()),
                                     .state = port};
                           });
        !status.ok()) {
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
  return streams_.Poll(
      now,
      [](uint32_t /*id*/, const UniverseStream& universe,
         const std::shared_ptr<usb_dmx::DmxPort>& port,
         const UniverseFrame& frame) {
        // An unplugged port keeps its frame for the replug.
        (void)port->Send(universe.ChannelsOf(frame));
      },
      kGiveBack);
}

}  // namespace wsc_server

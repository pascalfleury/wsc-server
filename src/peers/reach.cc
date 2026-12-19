#include "src/peers/reach.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/str_split.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "src/outputs/dmx512/dmx512_adapter.h"
#include "src/outputs/local_networks.h"
#include "src/usb_dmx/api/device_table.h"
#include "src/usb_dmx/api/dmx_ports.h"
#include "src/usb_dmx/api/usb_id.h"

namespace wsc_server {
namespace {

using Json = nlohmann::json;

std::string Dotted(const std::array<uint8_t, 4>& address) {
  return absl::StrJoin(address, ".");
}

std::optional<std::array<uint8_t, 4>> ParseDotted(const Json& json) {
  if (!json.is_string()) return std::nullopt;
  const absl::StatusOr<wsc::Ipv4AddrData> parsed =
      wsc::ParseIpv4AddrData(json.get<std::string>(), 0);
  if (!parsed.ok()) return std::nullopt;
  return std::array<uint8_t, 4>{(*parsed)[0], (*parsed)[1], (*parsed)[2],
                                (*parsed)[3]};
}

std::optional<usb_dmx::UsbId> ParseUsbId(const Json& json) {
  if (!json.is_string()) return std::nullopt;
  const std::string text = json.get<std::string>();
  const std::vector<std::string_view> parts = absl::StrSplit(text, ':');
  uint32_t vendor = 0;
  uint32_t product = 0;
  if (parts.size() != 2 || !absl::SimpleHexAtoi(parts[0], &vendor) ||
      !absl::SimpleHexAtoi(parts[1], &product) || vendor > UINT16_MAX ||
      product > UINT16_MAX) {
    return std::nullopt;
  }
  return usb_dmx::UsbId{.vendor = static_cast<uint16_t>(vendor),
                        .product = static_cast<uint16_t>(product)};
}

absl::Status NotReach(std::string_view why) {
  return absl::InvalidArgumentError(absl::StrCat("placement: ", why));
}

// The output that sends `protocol` to a network address; empty for the
// others.
std::string_view NetworkOutput(wsc::Protocol protocol) {
  switch (protocol) {
    case wsc::Protocol::kSacn:
      return "sacn";
    case wsc::Protocol::kArtNet:
      return "artnet";
    case wsc::Protocol::kOsc:
      return "osc";
    default:
      return "";
  }
}

bool HasDevice(const Reach& peer, const usb_dmx::PortSelector& ports) {
  return absl::c_any_of(peer.dongles, [&](const Dongle& dongle) {
    return (!ports.usb || dongle.usb == *ports.usb) &&
           absl::c_linear_search(dongle.universes, ports.universe);
  });
}

}  // namespace

Json ToJson(const Reach& reach) {
  Json networks = Json::array();
  for (const Ipv4Network& network : reach.networks.networks()) {
    networks.push_back({{"address", Dotted(network.address)},
                        {"netmask", Dotted(network.netmask)}});
  }
  Json dongles = Json::array();
  for (const Dongle& dongle : reach.dongles) {
    dongles.push_back({{"usb", usb_dmx::ToString(dongle.usb)},
                       {"universes", dongle.universes}});
  }
  return {{"id", reach.id},
          {"port", reach.port},
          {"outputs", reach.outputs},
          {"networks", networks},
          {"dongles", dongles}};
}

absl::StatusOr<Reach> ReachFromJson(const Json& json) {
  if (!json.is_object()) return NotReach("not an object");
  Reach reach;
  const auto id = json.find("id");
  const auto port = json.find("port");
  if (id == json.end() || !id->is_string() || id->get<std::string>().empty()) {
    return NotReach("no id");
  }
  reach.id = id->get<std::string>();
  if (port == json.end() || !port->is_number_unsigned() ||
      port->get<uint64_t>() == 0 || port->get<uint64_t>() > UINT16_MAX) {
    return NotReach("no port");
  }
  reach.port = port->get<uint16_t>();
  if (const auto outputs = json.find("outputs");
      outputs != json.end() && outputs->is_array()) {
    for (const Json& output : *outputs) {
      if (output.is_string()) {
        reach.outputs.push_back(output.get<std::string>());
      }
    }
  }
  std::vector<Ipv4Network> networks;
  if (const auto list = json.find("networks");
      list != json.end() && list->is_array()) {
    for (const Json& network : *list) {
      if (!network.is_object()) return NotReach("a network is no object");
      const auto address = ParseDotted(network.value("address", Json()));
      const auto netmask = ParseDotted(network.value("netmask", Json()));
      if (!address || !netmask) return NotReach("a network has no address");
      networks.push_back({.address = *address, .netmask = *netmask});
    }
  }
  reach.networks = LocalNetworks(std::move(networks));
  if (const auto list = json.find("dongles");
      list != json.end() && list->is_array()) {
    for (const Json& entry : *list) {
      if (!entry.is_object()) return NotReach("a dongle is no object");
      const std::optional<usb_dmx::UsbId> usb =
          ParseUsbId(entry.value("usb", Json()));
      if (!usb) return NotReach("a dongle has no USB ID");
      Dongle dongle{.usb = *usb, .universes = {}};
      const Json universes = entry.value("universes", Json::array());
      for (const Json& universe : universes) {
        if (!universe.is_number_unsigned() ||
            universe.get<uint64_t>() > UINT16_MAX) {
          return NotReach("a universe is out of range");
        }
        dongle.universes.push_back(universe.get<uint16_t>());
      }
      reach.dongles.push_back(std::move(dongle));
    }
  }
  return reach;
}

std::vector<Dongle> DonglesOf(const usb_dmx::DeviceTable& table) {
  std::vector<Dongle> dongles;
  for (const usb_dmx::DeviceEntry& device : table.devices) {
    if (device.state != usb_dmx::DeviceState::kPresent) continue;
    Dongle dongle{.usb = device.id, .universes = {}};
    for (const usb_dmx::DmxPortEntry& port : device.ports) {
      if (port.universe) dongle.universes.push_back(*port.universe);
    }
    if (!dongle.universes.empty()) dongles.push_back(std::move(dongle));
  }
  return dongles;
}

PeerIndices Choose(const wsc::Packet& packet, bool here,
                   std::span<const Reach> peers) {
  if (!packet.transport) return {};
  PeerIndices chosen;
  if (packet.transport->protocol == wsc::Protocol::kDmx512) {
    const absl::StatusOr<usb_dmx::PortSelector> ports = PortsOf(packet);
    // A port by its number is one of the server that gets the packet.
    if (!ports.ok() || ports->serial) return {};
    for (size_t i = 0; i < peers.size(); ++i) {
      if (HasDevice(peers[i], *ports)) chosen.push_back(i);
    }
    return chosen;
  }
  const std::string_view output = NetworkOutput(packet.transport->protocol);
  if (here || output.empty()) return {};
  for (size_t i = 0; i < peers.size(); ++i) {
    const Reach& peer = peers[i];
    if (absl::c_linear_search(peer.outputs, output) &&
        peer.networks.Sees(packet) &&
        (chosen.empty() || peer.id < peers[chosen[0]].id)) {
      chosen = {i};
    }
  }
  return chosen;
}

}  // namespace wsc_server

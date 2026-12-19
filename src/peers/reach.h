#ifndef WSC_SERVER_SRC_PEERS_REACH_H_
#define WSC_SERVER_SRC_PEERS_REACH_H_

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "absl/container/inlined_vector.h"
#include "absl/status/statusor.h"
#include "libwsc/packet.h"
#include "nlohmann/json.hpp"
#include "src/outputs/local_networks.h"
#include "src/usb_dmx/api/device_table.h"
#include "src/usb_dmx/api/usb_id.h"

namespace wsc_server {

// A USB DMX device and the universes of its outputs.
struct Dongle {
  usb_dmx::UsbId usb;
  std::vector<uint16_t> universes;
};

// What a server can output (DECISIONS.org D-46), as its /info/placement
// shows it to the other servers.
struct Reach {
  std::string id;     // server ID
  uint16_t port = 0;  // its WebSocket endpoint, on the host of its API
  // Those that are on, by the names that mDNS announces: "artnet", "sacn".
  std::vector<std::string> outputs;
  LocalNetworks networks{{}};
  std::vector<Dongle> dongles;
};

nlohmann::json ToJson(const Reach& reach);
// Fails with InvalidArgument when `json` is not a Reach.
absl::StatusOr<Reach> ReachFromJson(const nlohmann::json& json);

// The devices of `table` that are plugged in and have a universe.
std::vector<Dongle> DonglesOf(const usb_dmx::DeviceTable& table);

using PeerIndices = absl::InlinedVector<size_t, 2>;

// The peers that `packet` goes to (D-46), as indices into `peers`:
// - USB DMX: each peer with a device on the packet's universe (and USB ID);
// - sACN, Art-Net, OSC: when not `here`, the peer with the lowest ID among
//   those with the output on that see the target address;
// - others, and outputs addressed by their number on a server (SERIAL):
//   none.
PeerIndices Choose(const wsc::Packet& packet, bool here,
                   std::span<const Reach> peers);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_PEERS_REACH_H_

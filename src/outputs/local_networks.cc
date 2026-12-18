#include "src/outputs/local_networks.h"

#include <cstddef>
#include <cstdint>
#include <span>

#include "absl/algorithm/container.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"

namespace wsc_server {

bool LocalNetworks::Sees(const wsc::Packet& packet) const {
  if (!packet.transport ||
      (packet.header.flags & wsc::flags::kMulticast) != 0 ||
      packet.transport->addr_type != wsc::AddrType::kIpv4 ||
      packet.transport->addr_data.size() < 4) {
    return true;
  }
  const std::span<const uint8_t> to = packet.transport->addr_data.first(4);
  const bool broadcast = absl::c_all_of(to, [](uint8_t b) { return b == 255; });
  const bool multicast = to[0] >= 224 && to[0] <= 239;
  if (to[0] == 127 || broadcast || multicast) return true;
  return absl::c_any_of(networks_, [to](const Ipv4Network& net) {
    for (size_t i = 0; i < 4; ++i) {
      if ((to[i] & net.netmask[i]) != (net.address[i] & net.netmask[i])) {
        return false;
      }
    }
    return true;
  });
}

}  // namespace wsc_server

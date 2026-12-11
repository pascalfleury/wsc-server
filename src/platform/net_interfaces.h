#ifndef WSC_SERVER_SRC_PLATFORM_NET_INTERFACES_H_
#define WSC_SERVER_SRC_PLATFORM_NET_INTERFACES_H_

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "absl/status/statusor.h"

namespace wsc_server {

struct Ipv4Interface {
  std::string name;
  std::array<uint8_t, 4> address{};
  std::array<uint8_t, 4> netmask{};
};

// The IPv4 addresses of the interfaces that are up and can broadcast:
// loopback and point-to-point links are left out.
absl::StatusOr<std::vector<Ipv4Interface>> ListBroadcastInterfaces();

// The interface's directed broadcast address: address | ~netmask.
std::array<uint8_t, 4> DirectedBroadcast(const Ipv4Interface& iface);

// This machine's host name, without a domain; "wsc-server" when the OS
// does not say.
std::string HostName();

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_PLATFORM_NET_INTERFACES_H_

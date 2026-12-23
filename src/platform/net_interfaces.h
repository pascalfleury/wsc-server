#ifndef WSC_SERVER_SRC_PLATFORM_NET_INTERFACES_H_
#define WSC_SERVER_SRC_PLATFORM_NET_INTERFACES_H_

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"
#include "src/platform/ip_address.h"

namespace wsc_server {

struct Ipv4Interface {
  std::string name;  // as the OS's settings show it, in UTF-8
  Ipv4Address address{};
  Ipv4Address netmask{};
  uint32_t index = 0;  // another one when it was unplugged and is back
  friend bool operator==(const Ipv4Interface&, const Ipv4Interface&) = default;
};

// The IPv4 addresses of the interfaces that are up and can broadcast:
// loopback and point-to-point links are left out.
absl::StatusOr<std::vector<Ipv4Interface>> ListBroadcastInterfaces();

// The interface's directed broadcast address: address | ~netmask.
Ipv4Address DirectedBroadcast(const Ipv4Interface& iface);

// The index of the interface that has `address` (IPv4 or IPv6, as text); 0
// for an unspecified address (0.0.0.0, ::), which every interface has.
// invalid_argument when it is no address, not_found when no interface has it.
absl::StatusOr<uint32_t> InterfaceIndexOf(std::string_view address);

// The first label of a host name, cut to the 63 bytes that DNS allows without
// splitting a UTF-8 character.
std::string HostLabel(std::string_view host);

// This machine's host name as such a label; "wsc-server" when the OS
// does not say.
std::string HostName();

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_PLATFORM_NET_INTERFACES_H_

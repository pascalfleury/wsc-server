#ifndef WSC_SERVER_SRC_OUTPUTS_LOCAL_NETWORKS_H_
#define WSC_SERVER_SRC_OUTPUTS_LOCAL_NETWORKS_H_

#include <array>
#include <cstdint>
#include <utility>
#include <vector>

#include "libwsc/packet.h"
#include "src/platform/ip_address.h"

namespace wsc_server {

// An IPv4 network of one of this computer's interfaces.
struct Ipv4Network {
  Ipv4Address address{};
  Ipv4Address netmask{};

  friend bool operator==(const Ipv4Network&, const Ipv4Network&) = default;
};

// The networks this server can see, for the outputs' Place() (D-46).
class LocalNetworks {
 public:
  explicit LocalNetworks(std::vector<Ipv4Network> networks)
      : networks_(std::move(networks)) {}

  // Whether the packet's target is on one of the networks: always for a
  // packet without an IPv4 address, with MC = 1, or to a loopback, multicast
  // or broadcast address.
  [[nodiscard]] bool Sees(const wsc::Packet& packet) const;

  [[nodiscard]] const std::vector<Ipv4Network>& networks() const {
    return networks_;
  }

  friend bool operator==(const LocalNetworks&, const LocalNetworks&) = default;

 private:
  std::vector<Ipv4Network> networks_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_LOCAL_NETWORKS_H_

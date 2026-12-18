#include "src/outputs/local_networks.h"

#include <array>
#include <cstdint>

#include "gtest/gtest.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"

namespace wsc_server {
namespace {

// A packet to `address`; its descriptor views `address`.
wsc::Packet To(const std::array<uint8_t, 6>& address, uint16_t flags = 0) {
  return {
      .header = {.flags = static_cast<uint16_t>(wsc::flags::kTransport |
                                                wsc::flags::kGateway | flags),
                 .id = 1},
      .transport = wsc::TransportDescriptor{.protocol = wsc::Protocol::kArtNet,
                                            .iface = wsc::Iface::kUdp,
                                            .addr_type = wsc::AddrType::kIpv4,
                                            .addr_data = address,
                                            .params = {}},
      .body = wsc::StreamChannels{}};
}

const LocalNetworks kNetworks({{.address = {192, 168, 1, 10},
                                .netmask = {255, 255, 255, 0}}});

TEST(LocalNetworksTest, SeesTheTargetsOnItsNetworks) {
  constexpr std::array<std::array<uint8_t, 6>, 5> kSeen = {{
      {192, 168, 1, 77, 0x19, 0x36},
      {192, 168, 1, 255, 0x19, 0x36},
      {255, 255, 255, 255, 0x19, 0x36},
      {127, 0, 0, 1, 0x19, 0x36},
      {239, 255, 0, 1, 0x15, 0xC0},
  }};
  for (const std::array<uint8_t, 6>& address : kSeen) {
    EXPECT_TRUE(kNetworks.Sees(To(address))) << static_cast<int>(address[0]);
  }
  constexpr std::array<uint8_t, 6> kElsewhere = {10, 0, 0, 7, 0x19, 0x36};
  EXPECT_TRUE(kNetworks.Sees(To(kElsewhere, wsc::flags::kMulticast)));
}

TEST(LocalNetworksTest, DoesNotSeeUnicastTargetsElsewhere) {
  constexpr std::array<uint8_t, 6> kOther = {10, 0, 0, 7, 0x19, 0x36};
  constexpr std::array<uint8_t, 6> kNextDoor = {192, 168, 2, 7, 0x19, 0x36};
  EXPECT_FALSE(kNetworks.Sees(To(kOther)));
  EXPECT_FALSE(kNetworks.Sees(To(kNextDoor)));
}

}  // namespace
}  // namespace wsc_server

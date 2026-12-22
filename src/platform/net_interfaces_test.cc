#include "src/platform/net_interfaces.h"

#include <cstdint>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;

TEST(NetInterfacesTest, DirectedBroadcastSetsTheHostBits) {
  EXPECT_THAT(DirectedBroadcast({.name = "eth0",
                                 .address = {192, 168, 1, 20},
                                 .netmask = {255, 255, 255, 0}}),
              ElementsAre(192, 168, 1, 255));
  EXPECT_THAT(DirectedBroadcast({.name = "artnet",
                                 .address = {2, 0, 0, 7},
                                 .netmask = {255, 0, 0, 0}}),
              ElementsAre(2, 255, 255, 255));
  EXPECT_THAT(DirectedBroadcast({.name = "odd",
                                 .address = {10, 1, 2, 3},
                                 .netmask = {255, 255, 252, 0}}),
              ElementsAre(10, 1, 3, 255));
}

// The machine's own interfaces: whatever they are, the listing succeeds and
// leaves out loopback.
TEST(NetInterfacesTest, HostNameHasNoDomain) {
  const std::string name = HostName();
  EXPECT_FALSE(name.empty());
  EXPECT_EQ(name.find('.'), std::string::npos);
}

// The server's default name: longer than its own schema allows, it kept the
// server from starting.
TEST(NetInterfacesTest, AHostLabelFitsDns) {
  EXPECT_EQ(HostLabel("booth.example.org"), "booth");
  EXPECT_EQ(HostLabel(std::string(64, 'a')), std::string(63, 'a'));
  // The 63rd byte is the first half of an e with an accent.
  EXPECT_EQ(HostLabel(std::string(62, 'a') + "\xC3\xA9"), std::string(62, 'a'));
}

TEST(NetInterfacesTest, ListsThisMachinesInterfacesWithoutLoopback) {
  const absl::StatusOr<std::vector<Ipv4Interface>> list =
      ListBroadcastInterfaces();
  ASSERT_TRUE(list.ok()) << list.status();
  for (const Ipv4Interface& iface : *list) {
    EXPECT_NE(iface.address[0], 127) << iface.name;
    EXPECT_NE(iface.netmask[0], 0) << iface.name;
  }
}

TEST(NetInterfacesTest, FindsTheInterfaceOfAnAddress) {
  const absl::StatusOr<uint32_t> loopback = InterfaceIndexOf("127.0.0.1");
  ASSERT_TRUE(loopback.ok()) << loopback.status();
  EXPECT_GT(*loopback, 0U);
  EXPECT_EQ(InterfaceIndexOf("0.0.0.0").value_or(1), 0U);
  EXPECT_EQ(InterfaceIndexOf("::").value_or(1), 0U);
  // TEST-NET-3 (RFC 5737): no interface has it.
  EXPECT_TRUE(absl::IsNotFound(InterfaceIndexOf("203.0.113.77").status()));
  EXPECT_TRUE(absl::IsInvalidArgument(InterfaceIndexOf("stage-left").status()));
}

}  // namespace
}  // namespace wsc_server

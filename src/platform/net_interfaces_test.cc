#include "src/platform/net_interfaces.h"

#include <string>
#include <vector>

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

TEST(NetInterfacesTest, ListsThisMachinesInterfacesWithoutLoopback) {
  const absl::StatusOr<std::vector<Ipv4Interface>> list =
      ListBroadcastInterfaces();
  ASSERT_TRUE(list.ok()) << list.status();
  for (const Ipv4Interface& iface : *list) {
    EXPECT_NE(iface.address[0], 127) << iface.name;
    EXPECT_NE(iface.netmask[0], 0) << iface.name;
  }
}

}  // namespace
}  // namespace wsc_server

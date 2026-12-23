#include "src/outputs/network_interfaces.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/platform/ip_address.h"
#include "src/platform/net_interfaces.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::Optional;

using Address = Ipv4Address;

const Ipv4Interface kLighting = {
    .name = "eth0", .address = {2, 0, 0, 7}, .netmask = {255, 0, 0, 0}};
const Ipv4Interface kWifi = {.name = "wlan0",
                             .address = {192, 168, 1, 5},
                             .netmask = {255, 255, 255, 0}};

class NetworkInterfacesTest : public testing::Test {
 protected:
  absl::StatusOr<std::vector<Ipv4Interface>> found_ =
      std::vector<Ipv4Interface>{kLighting};
  NetworkInterfaces network_{[this] { return found_; }};
};

TEST_F(NetworkInterfacesTest, WithoutNamesUsesAllAlsoThoseThatComeLater) {
  EXPECT_TRUE(network_.Refresh({}));
  EXPECT_FALSE(network_.Refresh({}));
  found_ = std::vector<Ipv4Interface>{kLighting, kWifi};
  EXPECT_TRUE(network_.Refresh({}));
  EXPECT_THAT(network_.current()->interfaces, ElementsAre(kLighting, kWifi));
  EXPECT_THAT(network_.current()->multicast,
              Optional(ElementsAre(kLighting.address, kWifi.address)));
}

TEST_F(NetworkInterfacesTest, IgnoresWhatIsNotNamed) {
  EXPECT_TRUE(network_.Refresh({"eth0"}));
  found_->push_back(kWifi);
  EXPECT_FALSE(network_.Refresh({"eth0"}));
  EXPECT_THAT(network_.current()->interfaces, ElementsAre(kLighting));
  ASSERT_EQ(network_.All().size(), 2u);
  EXPECT_TRUE(network_.All()[0].used);
  EXPECT_FALSE(network_.All()[1].used);
}

TEST_F(NetworkInterfacesTest, TellsItsFollowersOfEachChange) {
  EXPECT_TRUE(network_.Refresh({}));
  std::vector<size_t> counts;
  NetworkInterfaces::Follower follower =
      network_.Follow([&counts](const NetworkInterfaces::Current& now) {
        counts.push_back(now.interfaces.size());
      });
  EXPECT_FALSE(network_.Refresh({}));
  found_->push_back(kWifi);
  EXPECT_TRUE(network_.Refresh({}));
  EXPECT_THAT(counts, ElementsAre(2));
  follower.reset();
  found_->pop_back();
  EXPECT_TRUE(network_.Refresh({}));
  EXPECT_THAT(counts, ElementsAre(2));
}

// Levels for the lighting network must not go out on the Wi-Fi meanwhile.
TEST_F(NetworkInterfacesTest, ANamedInterfaceMayBeMissing) {
  found_ = std::vector<Ipv4Interface>{kWifi};
  EXPECT_TRUE(network_.Refresh({"eth0"}));
  EXPECT_THAT(network_.current()->interfaces, IsEmpty());
  EXPECT_THAT(network_.current()->multicast, Optional(IsEmpty()));
  ASSERT_EQ(network_.All().size(), 2u);
  EXPECT_EQ(network_.All()[1].name, "eth0");
  EXPECT_FALSE(network_.All()[1].interface.has_value());

  found_->push_back(kLighting);
  EXPECT_TRUE(network_.Refresh({"eth0"}));
  EXPECT_THAT(network_.current()->interfaces, ElementsAre(kLighting));
}

// The same name and address, but its sockets belong to the one that went.
TEST_F(NetworkInterfacesTest, AnInterfacePluggedInAgainIsAnotherOne) {
  EXPECT_TRUE(network_.Refresh({}));
  found_->front().index = 9;
  EXPECT_TRUE(network_.Refresh({}));
}

TEST_F(NetworkInterfacesTest, WithoutAnyTheOsChooses) {
  EXPECT_EQ(network_.current()->multicast, std::nullopt);
  EXPECT_EQ(network_.current()->networks, std::nullopt);
  found_ = std::vector<Ipv4Interface>{};
  EXPECT_TRUE(network_.Refresh({}));
  EXPECT_EQ(network_.current()->multicast, std::nullopt);
}

TEST_F(NetworkInterfacesTest, KeepsTheLastOnesWhenTheOsDoesNotAnswer) {
  EXPECT_TRUE(network_.Refresh({}));
  found_ = absl::UnavailableError("no answer");
  EXPECT_FALSE(network_.Refresh({}));
  EXPECT_THAT(network_.current()->interfaces, ElementsAre(kLighting));
}

}  // namespace
}  // namespace wsc_server

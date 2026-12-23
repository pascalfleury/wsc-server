#include "src/outputs/rdm/rdm_devices.h"

#include <array>
#include <cstdint>
#include <optional>
#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/artnet/artnet.h"
#include "src/platform/ip_address.h"
#include "testing/fake_datagram_sender.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::Optional;

constexpr Ipv4Address kIp = {10, 0, 0, 5};
constexpr Ipv4Address kOther = {10, 0, 0, 6};

std::array<uint8_t, 6> Bytes(uint8_t device) {
  return {0x65, 0x74, 0, 0, 0, device};
}

artnet::TodData Tod(uint16_t port_address, const std::vector<uint8_t>& devices,
                    int total = -1, uint8_t block = 0) {
  artnet::TodData tod = {
      .port = 1,
      .bind_index = 1,
      .port_address = port_address,
      .available = true,
      .uid_total = static_cast<uint16_t>(
          total < 0 ? static_cast<int>(devices.size()) : total),
      .block_count = block,
      .uids = {}};
  for (const uint8_t device : devices) tod.uids.push_back(Bytes(device));
  return tod;
}

class RdmDevicesTest : public ::testing::Test {
 protected:
  // The last numbers of the devices' UIDs.
  std::vector<uint32_t> Listed(
      const std::optional<Ipv4Address>& gateway = std::nullopt) {
    std::vector<uint32_t> ids;
    for (const RdmDevice& device : devices_.List(gateway)) {
      ids.push_back(device.uid.device);
    }
    return ids;
  }
  void Node(const std::vector<uint16_t>& rdm_ports) {
    devices_.OnNode({.ip = kIp,
                     .bind_index = 1,
                     .port_addresses = rdm_ports,
                     .rdm_port_addresses = rdm_ports},
                    now_);
  }
  void Advance(absl::Duration by) {
    now_ += by;
    devices_.Tick(now_);
  }

  FakeDatagramSender sender_;
  RdmDevices devices_{{7}, sender_, 4096};
  absl::Time now_ = absl::UnixEpoch();
};

TEST_F(RdmDevicesTest, AsksThePortsOfANodeForTheirDevices) {
  EXPECT_EQ(devices_.Tick(now_), absl::InfiniteFuture());
  Node({3, 7});  // 7 is excluded
  EXPECT_EQ(devices_.Tick(now_), now_ + RdmDevices::kAskInterval);
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_EQ(sender_.sent[0].to,
            (Ipv4Endpoint{.address = kIp, .port = artnet::kPort}));
  EXPECT_EQ(sender_.sent[0].bytes[9], 0x80);  // ArtTodRequest
  EXPECT_EQ(sender_.sent[0].bytes[24], 3);

  // Polls answered in between do not make it ask sooner.
  Node({3, 7});
  Advance(RdmDevices::kAskInterval - absl::Seconds(1));
  EXPECT_EQ(sender_.sent.size(), 1u);
  Advance(absl::Seconds(1));
  EXPECT_EQ(sender_.sent.size(), 2u);

  // Asked again soon when the gateway still looks for devices.
  artnet::TodData none = Tod(3, {});
  none.available = false;
  devices_.OnTodData(kIp, none, now_);
  Advance(RdmDevices::kAskAgain);
  EXPECT_EQ(sender_.sent.size(), 3u);
}

TEST_F(RdmDevicesTest, ListsDevices) {
  devices_.OnTodData(kIp, Tod(3, {2, 1}), now_);
  devices_.OnTodData(kOther, Tod(4, {9}), now_);
  devices_.OnTodData(kIp, Tod(7, {8}), now_);  // excluded
  EXPECT_THAT(Listed(), ElementsAre(1, 2, 9));
  EXPECT_THAT(Listed(kOther), ElementsAre(9));

  // The next table replaces the first.
  devices_.OnTodData(kIp, Tod(3, {2}), now_);
  EXPECT_THAT(Listed(kIp), ElementsAre(2));
  devices_.OnTodData(kIp, Tod(3, {}), now_);
  EXPECT_THAT(Listed(kIp), IsEmpty());
}

TEST_F(RdmDevicesTest, TwoPortsWithOneAddressKeepBothTables) {
  artnet::TodData second = Tod(3, {2});
  second.port = 2;
  devices_.OnTodData(kIp, Tod(3, {1}), now_);
  devices_.OnTodData(kIp, second, now_);
  EXPECT_THAT(Listed(), ElementsAre(1, 2));
  devices_.OnTodData(kIp, Tod(3, {1}), now_);
  EXPECT_THAT(Listed(), ElementsAre(1, 2));
}

TEST_F(RdmDevicesTest, PutsATableInBlocksTogether) {
  devices_.OnTodData(kIp, Tod(3, {1, 2}, 3, 0), now_);
  EXPECT_THAT(Listed(), IsEmpty());
  devices_.OnTodData(kIp, Tod(3, {3}, 3, 1), now_);
  EXPECT_THAT(Listed(), ElementsAre(1, 2, 3));

  // Block 1 is lost: the old table stays until a whole one comes.
  devices_.OnTodData(kIp, Tod(3, {4}, 3, 0), now_);
  devices_.OnTodData(kIp, Tod(3, {6}, 3, 2), now_);
  EXPECT_THAT(Listed(), ElementsAre(1, 2, 3));
  devices_.OnTodData(kIp, Tod(3, {5}, 3, 1), now_);
  EXPECT_THAT(Listed(), ElementsAre(1, 2, 3));
}

TEST_F(RdmDevicesTest, ForgetsDevicesThatAreNoLongerListed) {
  devices_.OnTodData(kIp, Tod(3, {1}), now_);
  Advance(RdmDevices::kTimeout - absl::Seconds(1));
  EXPECT_THAT(Listed(), ElementsAre(1));
  // The node still answers polls, but sends no table; one that only ever
  // begins does not keep the old one.
  Node({3});
  devices_.OnTodData(kIp, Tod(3, {1}, 2, 0), now_);
  Advance(absl::Seconds(1));
  EXPECT_THAT(Listed(), IsEmpty());

  const size_t asked = sender_.sent.size();
  Advance(RdmDevices::kTimeout);  // the node is gone too
  EXPECT_EQ(sender_.sent.size(), asked);
  EXPECT_EQ(devices_.Tick(now_), absl::InfiniteFuture());
}

// The limits per port and table multiply to millions: a total caps them.
TEST_F(RdmDevicesTest, HoldsALimitedNumberOfDevicesInAll) {
  RdmDevices capped({}, sender_, 3);
  capped.OnTodData(kIp, Tod(3, {1, 2}), now_);
  capped.OnTodData(kIp, Tod(4, {3, 4}), now_);  // one too many: refused
  EXPECT_EQ(capped.List(std::nullopt).size(), 2u);
  capped.OnTodData(kIp, Tod(3, {1, 2, 5}), now_);  // replaces its own two
  EXPECT_EQ(capped.List(std::nullopt).size(), 3u);
}

TEST_F(RdmDevicesTest, HoldsALimitedNumberOfPortsAndDevices) {
  for (uint32_t i = 0; i < RdmDevices::kMaxPorts + 10; ++i) {
    devices_.OnTodData(
        {10, 1, static_cast<uint8_t>(i >> 8), static_cast<uint8_t>(i & 0xFF)},
        Tod(3, {1}), now_);
  }
  EXPECT_EQ(devices_.List(std::nullopt).size(), RdmDevices::kMaxPorts);
}

}  // namespace
}  // namespace wsc_server

#include "src/outputs/rdm/rdmnet_devices.h"

#include <cstdint>
#include <utility>
#include <variant>
#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::Pair;

constexpr rdm::Uid kGateway = {.manufacturer = 0x1111, .device = 1};
constexpr rdm::Uid kFixture = {.manufacturer = 0x6574, .device = 2};

class RdmnetDevicesTest : public ::testing::Test {
 protected:
  // The parameters asked for since the last call, with the data.
  std::vector<std::pair<uint16_t, std::vector<uint8_t>>> Asked() {
    devices_.Tick(now_);
    return std::exchange(asked_, {});
  }
  void Answer(uint16_t pid, std::vector<uint8_t> data, bool nack = false) {
    EXPECT_TRUE(devices_.OnAnswer({.sequence = 1,
                                   .gateway = kGateway,
                                   .uid = kGateway,
                                   .pid = pid,
                                   .nack = nack,
                                   .data = std::move(data)},
                                  now_));
  }
  // The devices with their endpoints.
  std::vector<std::pair<rdm::Uid, uint16_t>> List() {
    std::vector<std::pair<rdm::Uid, uint16_t>> list;
    for (const RdmDevice& device : devices_.List()) {
      list.emplace_back(device.uid, std::get<RdmnetPort>(device.port).endpoint);
    }
    return list;
  }

  absl::Time now_ = absl::FromUnixSeconds(1000);
  std::vector<std::pair<uint16_t, std::vector<uint8_t>>> asked_;
  RdmnetDevices devices_{[this](const rdmnet::Command& command) {
                           EXPECT_EQ(command.gateway, kGateway);
                           EXPECT_EQ(command.endpoint, rdmnet::kRootEndpoint);
                           EXPECT_FALSE(command.set);
                           asked_.emplace_back(command.pid, command.data);
                         },
                         4096};
};

TEST_F(RdmnetDevicesTest, FindsTheDevicesBehindAGateway) {
  devices_.OnGateways({kGateway}, now_);
  EXPECT_THAT(List(), ElementsAre(Pair(kGateway, 0)));
  EXPECT_THAT(Asked(), ElementsAre(Pair(0x0900, IsEmpty())));
  EXPECT_THAT(Asked(), IsEmpty());

  Answer(0x0900, {0, 0, 0, 7, 0, 3, 1});
  EXPECT_THAT(Asked(), ElementsAre(Pair(0x090B, ElementsAre(0, 3))));
  Answer(0x090B, {0, 3, 0, 0, 0, 1, 0x65, 0x74, 0, 0, 0, 2});
  EXPECT_THAT(List(), ElementsAre(Pair(kGateway, 0), Pair(kFixture, 3)));

  // The gateway reports that this port's devices changed.
  Answer(0x090C, {0, 3, 0, 0, 0, 2});
  EXPECT_THAT(Asked(), ElementsAre(Pair(0x090B, ElementsAre(0, 3))));
  Answer(0x090B, {0, 3, 0, 0, 0, 2});
  EXPECT_THAT(List(), ElementsAre(Pair(kGateway, 0)));

  now_ += RdmnetDevices::kAskInterval;
  EXPECT_THAT(Asked(), testing::SizeIs(2));
  devices_.OnGateways({}, now_);
  EXPECT_THAT(List(), IsEmpty());
}

// The limits per gateway and endpoint multiply: a total caps them.
TEST(RdmnetDevicesLimitTest, HoldsALimitedNumberOfDevicesInAll) {
  const absl::Time now = absl::FromUnixSeconds(1000);
  RdmnetDevices capped([](const rdmnet::Command&) {}, 1);
  const auto answer = [&](uint16_t pid, std::vector<uint8_t> data) {
    capped.OnAnswer({.sequence = 1,
                     .gateway = kGateway,
                     .uid = kGateway,
                     .pid = pid,
                     .nack = false,
                     .data = std::move(data)},
                    now);
  };
  capped.OnGateways({kGateway}, now);
  answer(0x0900, {0, 0, 0, 7, 0, 3, 1, 0, 4, 1});  // endpoints 3 and 4
  answer(0x090B, {0, 3, 0, 0, 0, 1, 0x65, 0x74, 0, 0, 0, 2});
  answer(0x090B, {0, 4, 0, 0, 0, 1, 0x65, 0x74, 0, 0, 0, 3});  // too many
  EXPECT_EQ(capped.List().size(), 2u);  // the gateway and one device
}

TEST_F(RdmnetDevicesTest, AsksAgainWithoutAnAnswerAndLaterAfterARefusal) {
  devices_.OnGateways({kGateway}, now_);
  EXPECT_THAT(Asked(), testing::SizeIs(1));
  now_ += RdmnetDevices::kAskAgain;
  EXPECT_THAT(Asked(), testing::SizeIs(1));
  Answer(0x0900, {0, 0}, /*nack=*/true);
  now_ += RdmnetDevices::kAskAgain;
  EXPECT_THAT(Asked(), IsEmpty());
}

TEST_F(RdmnetDevicesTest, IgnoresWhatMakesNoSense) {
  devices_.OnGateways({kGateway}, now_);
  Answer(0x0900, {});
  Answer(0x0900, {0, 0, 0, 7, 0});
  Answer(0x090B, {0});
  Answer(0x090B, {0, 9, 0, 0, 0, 1, 0x65, 0x74, 0, 0, 0, 2});  // no such port
  Answer(0x090C, {});
  EXPECT_THAT(List(), ElementsAre(Pair(kGateway, 0)));
  EXPECT_FALSE(devices_.OnAnswer(
      {.gateway = kGateway, .uid = kGateway, .pid = 0x0060, .data = {}}, now_));
}

}  // namespace
}  // namespace wsc_server

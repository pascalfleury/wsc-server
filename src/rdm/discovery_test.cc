#include "src/rdm/discovery.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/rdm/rdm.h"
#include "testing/fake_rdm_line.h"

namespace wsc_server::rdm {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::SizeIs;

constexpr Uid kServer = {.manufacturer = 0x7FF0, .device = 1};

Uid Device(uint32_t id) { return {.manufacturer = 0x6574, .device = id}; }

class DiscoveryTest : public ::testing::Test {
 protected:
  void Step() { discovery_.OnAnswer(line_.Answer(discovery_.Next().message)); }
  // Returns the number of messages; stops at `limit`.
  int Search(int limit = 100000) {
    int steps = 0;
    do {
      Step();
    } while (++steps < limit && discovery_.searching());
    return steps;
  }

  FakeRdmLine line_;
  Discovery discovery_{kServer};
};

TEST_F(DiscoveryTest, AnEmptyLineTakesOneQuestionAfterTheUnmutes) {
  EXPECT_EQ(Search(), 4);
  EXPECT_THAT(discovery_.devices(), IsEmpty());
}

TEST_F(DiscoveryTest, FindsDevicesWhoseAnswersCollide) {
  for (uint32_t i = 0; i < 32; ++i) line_.devices[Device(i * 7919)] = {};
  line_.devices[{.manufacturer = 0x0001, .device = 1}] = {};
  // Left muted by another controller.
  line_.devices[{.manufacturer = 0x7FFF, .device = 0xFFFFFFFE}].muted = true;
  EXPECT_LT(Search(), 1000);
  EXPECT_THAT(discovery_.devices(), SizeIs(34));
}

TEST_F(DiscoveryTest, NoticesWhatComesAndGoes) {
  line_.devices[Device(1)] = {};
  line_.devices[Device(2)] = {};
  Search();
  EXPECT_THAT(discovery_.devices(), ElementsAre(Device(1), Device(2)));

  line_.devices[Device(3)] = {};
  const FakeRdmLine::Device unplugged = line_.devices[Device(1)];
  EXPECT_TRUE(unplugged.muted);
  line_.devices.erase(Device(1));
  for (int i = 0; i < 8; ++i) Search();
  EXPECT_THAT(discovery_.devices(), ElementsAre(Device(2), Device(3)));

  // Back with its power never lost, so still muted.
  line_.devices[Device(1)] = unplugged;
  for (int i = 0; i < 8; ++i) Search();
  EXPECT_THAT(discovery_.devices(), SizeIs(3));
}

TEST_F(DiscoveryTest, OneLostAnswerDoesNotLoseTheDevice) {
  line_.devices[Device(1)] = {};
  Search();
  for (int i = 0; i < 20; ++i) {
    const Discovery::Step step = discovery_.Next();
    discovery_.OnAnswer(i % 2 == 0 ? std::vector<uint8_t>{}
                                   : line_.Answer(step.message));
    EXPECT_THAT(discovery_.devices(), SizeIs(1));
  }
}

TEST_F(DiscoveryTest, ADeviceThatIsNeverSilentDoesNotHideOthers) {
  line_.devices[Device(5)] = {.ignores_mute = true};
  line_.devices[Device(6)] = {};
  line_.devices[Device(900)] = {};
  EXPECT_LT(Search(), 1000);
  EXPECT_THAT(discovery_.devices(),
              ElementsAre(Device(5), Device(6), Device(900)));
}

TEST_F(DiscoveryTest, ADeviceThatCannotBeMutedIsNotListed) {
  line_.devices[Device(5)] = {.deaf = true};
  line_.devices[Device(6)] = {};
  EXPECT_LT(Search(), 1000);
  EXPECT_THAT(discovery_.devices(), ElementsAre(Device(6)));
}

TEST_F(DiscoveryTest, NoiseEndsTheSearch) {
  line_.noise = true;
  EXPECT_LT(Search(), 100);
  EXPECT_THAT(discovery_.devices(), IsEmpty());
}

TEST_F(DiscoveryTest, EndlessNewDevicesEndTheSearch) {
  FakeRdmLine one;
  uint32_t next = 0;
  int steps = 0;
  do {
    const std::vector<uint8_t> message = discovery_.Next().message;
    one.devices = {{Device(next), {.deaf = true}}};
    if (message[21] == 1) one.devices = {{Device(++next), {.deaf = true}}};
    discovery_.OnAnswer(one.Answer(message));
  } while (++steps < 100000 && discovery_.searching());
  EXPECT_LT(steps, 5000);
}

// The faulty devices of OLA's DiscoveryAgentTest (common/rdm/, LGPL-2.1+),
// with its UIDs: two manufacturers, so that branches split between them.
constexpr Uid kNormal = {.manufacturer = 0x7A70, .device = 0x2002};
constexpr Uid kFaulty = {.manufacturer = 0x7A77, .device = 0x2002};
constexpr Uid kFaulty2 = {.manufacturer = 0x7A77, .device = 0x3030};

TEST_F(DiscoveryTest, FindsWhatComesAndGoesAcrossManufacturers) {
  constexpr Uid kGoes = {.manufacturer = 0x7A70, .device = 0x2001};
  constexpr Uid kComes = {.manufacturer = 0x8080, .device = 0x103456};
  line_.devices[kGoes] = {};
  line_.devices[kNormal] = {};
  line_.devices[kFaulty] = {};
  Search();
  EXPECT_THAT(discovery_.devices(), ElementsAre(kGoes, kNormal, kFaulty));
  line_.devices.erase(kGoes);
  line_.devices[kComes] = {};
  for (int i = 0; i < 8; ++i) Search();
  EXPECT_THAT(discovery_.devices(), ElementsAre(kNormal, kFaulty, kComes));
}

TEST_F(DiscoveryTest, TwoDevicesThatAreNeverSilentDoNotHideOthers) {
  line_.devices[kNormal] = {};
  line_.devices[kFaulty] = {.ignores_mute = true};
  line_.devices[kFaulty2] = {.ignores_mute = true};
  EXPECT_LT(Search(), 1000);
  EXPECT_THAT(discovery_.devices(), ElementsAre(kNormal, kFaulty, kFaulty2));
}

TEST_F(DiscoveryTest, TwoDevicesThatCannotBeMutedAreNotListed) {
  line_.devices[kNormal] = {};
  line_.devices[kFaulty] = {.deaf = true};
  line_.devices[kFaulty2] = {.deaf = true};
  EXPECT_LT(Search(), 1000);
  EXPECT_THAT(discovery_.devices(), ElementsAre(kNormal));
}

TEST_F(DiscoveryTest, FindsADeviceWhoseAnswerHasAByteTooMany) {
  line_.devices[kNormal] = {};
  line_.devices[kFaulty] = {.extra_bytes = 1};
  EXPECT_LT(Search(), 1000);
  EXPECT_THAT(discovery_.devices(), ElementsAre(kNormal, kFaulty));
}

// Its answers never decode, so it cannot be found; the others must be, on
// either side of it.
TEST_F(DiscoveryTest, ADeviceWhoseAnswerIsCutShortDoesNotHideOthers) {
  constexpr Uid kAfter = {.manufacturer = 0x8080, .device = 0x1234};
  line_.devices[kNormal] = {};
  line_.devices[kFaulty] = {.extra_bytes = -1};
  line_.devices[kAfter] = {};
  EXPECT_LT(Search(), 1000);
  EXPECT_THAT(discovery_.devices(), ElementsAre(kNormal, kAfter));
}

TEST_F(DiscoveryTest, DevicesThatCompareUidsWronglyDoNotHideOthers) {
  constexpr Uid kAfter = {.manufacturer = 0x8080, .device = 0x1234};
  line_.devices[kNormal] = {};
  line_.devices[kFaulty] = {.bipolar = true};
  line_.devices[kFaulty2] = {.bipolar = true};
  line_.devices[kAfter] = {};
  EXPECT_LT(Search(), 1000);
  EXPECT_THAT(discovery_.devices(), testing::IsSupersetOf({kNormal, kAfter}));
}

TEST_F(DiscoveryTest, FindsDevicesThatMuteOnlyAtTheThirdTry) {
  line_.devices[kNormal] = {};
  line_.devices[kFaulty] = {.ignored_mutes = 2};
  line_.devices[kFaulty2] = {.ignored_mutes = 2};
  Search();
  EXPECT_THAT(discovery_.devices(), ElementsAre(kNormal, kFaulty, kFaulty2));
  line_.devices[kFaulty].ignored_mutes = 2;
  line_.devices[kFaulty2].ignored_mutes = 2;
  for (int i = 0; i < 8; ++i) Search();
  EXPECT_THAT(discovery_.devices(), ElementsAre(kNormal, kFaulty, kFaulty2));
}

TEST_F(DiscoveryTest, FindsTheDevicesBehindProxies) {
  constexpr Uid kProxy = {.manufacturer = 0x1010, .device = 0x2002};
  constexpr Uid kProxy2 = {.manufacturer = 0x1010, .device = 0x1999};
  line_.devices[kProxy] = {};
  line_.devices[kProxy2] = {};
  for (const uint16_t manufacturer :
       std::array<uint16_t, 4>{0x7A70, 0x8080, 0x9000, 0x1020}) {
    line_.devices[{.manufacturer = manufacturer, .device = 0x5678}] = {
        .proxy = kProxy};
    line_.devices[{.manufacturer = static_cast<uint16_t>(manufacturer + 1),
                   .device = 0x5678}] = {.proxy = kProxy2};
  }
  line_.devices[{.manufacturer = 0x0001, .device = 0x00000001}] = {};
  line_.devices[{.manufacturer = 0x0001, .device = 0x10000001}] = {};
  EXPECT_LT(Search(), 2000);
  EXPECT_THAT(discovery_.devices(), SizeIs(12));
}

// OLA lists it; E1.20 does not allow it, and the search never asks for it.
TEST_F(DiscoveryTest, ADeviceWithTheBroadcastUidDoesNotHideOthers) {
  line_.devices[{.manufacturer = 0xFFFF, .device = 0xFFFFFFFF}] = {};
  line_.devices[kNormal] = {};
  EXPECT_LT(Search(), 1000);
  EXPECT_THAT(discovery_.devices(), ElementsAre(kNormal));
}

TEST(DiscoveryMessageTest, DecodesOnlyWholeAnswers) {
  FakeRdmLine line;
  line.devices[Device(0x01020304)] = {};
  const std::vector<uint8_t> answer =
      line.Answer(EncodeBranch(kServer, Device(0), Device(0xFFFFFFFE), 1));
  ASSERT_THAT(answer, SizeIs(24));
  EXPECT_EQ(DecodeBranchAnswer(answer), Device(0x01020304));
  // Receivers may miss the first bytes of the preamble.
  EXPECT_EQ(DecodeBranchAnswer(std::span(answer).subspan(7)),
            Device(0x01020304));
  for (size_t size = 0; size < answer.size(); ++size) {
    EXPECT_FALSE(DecodeBranchAnswer(std::span(answer).first(size)).has_value())
        << size;
  }
  // Its missing bytes would read as the UID 0000:00000000.
  std::vector<uint8_t> zeros(20, 0);
  std::fill_n(zeros.begin(), 7, uint8_t{0xFE});
  zeros[7] = 0xAA;
  EXPECT_FALSE(DecodeBranchAnswer(zeros).has_value());
}

}  // namespace
}  // namespace wsc_server::rdm

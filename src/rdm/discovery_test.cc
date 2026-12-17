#include "src/rdm/discovery.h"

#include <algorithm>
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

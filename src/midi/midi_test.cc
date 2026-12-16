#include "src/midi/midi.h"

#include <array>
#include <string>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server::midi {
namespace {

using ::testing::ElementsAre;

constexpr Timecode kTime = {.hours = 21,
                            .minutes = 58,
                            .seconds = 37,
                            .frames = 20,
                            .rate = MtcRate::k25};

TEST(MidiTest, EncodesChannelMessages) {
  EXPECT_THAT(ChannelMessage(Kind::kNote, 1, 60, 127),
              ElementsAre(0x90, 60, 127));
  EXPECT_THAT(ChannelMessage(Kind::kControlChange, 16, 7, 0),
              ElementsAre(0xBF, 7, 0));
  EXPECT_THAT(ChannelMessage(Kind::kProgramChange, 2, 5, 99),
              ElementsAre(0xC1, 5));
}

TEST(MidiTest, EncodesShowControl) {
  EXPECT_THAT(
      ShowControl(0x05, MscFormat::kLighting, MscCommand::kGo, "10.5", "2"),
      ElementsAre(0xF0, 0x7F, 0x05, 0x02, 0x01, 0x01, '1', '0', '.', '5', 0x00,
                  '2', 0xF7));
  EXPECT_THAT(
      ShowControl(kMscAllCall, MscFormat::kSound, MscCommand::kGoOff, "7", ""),
      ElementsAre(0xF0, 0x7F, 0x7F, 0x02, 0x10, 0x0B, '7', 0xF7));
}

TEST(MidiTest, ChecksCueNumbers) {
  EXPECT_TRUE(CheckCueNumber("10.5").ok());
  EXPECT_TRUE(CheckCueNumber(std::string(32, '1')).ok());
  EXPECT_FALSE(CheckCueNumber("").ok());
  EXPECT_FALSE(CheckCueNumber("4a").ok());
  EXPECT_FALSE(CheckCueNumber(std::string(33, '1')).ok());
}

TEST(MidiTest, EncodesTimecode) {
  // Hours byte: 25 fps is 1 in bits 5 and 6.
  EXPECT_THAT(FullFrame(kTime), ElementsAre(0xF0, 0x7F, 0x7F, 0x01, 0x01, 0x35,
                                            58, 37, 20, 0xF7));
  // Low nibble first: frames 0x14, seconds 0x25, minutes 0x3A, hours 0x35.
  constexpr std::array kExpected = {0x04, 0x11, 0x25, 0x32,
                                    0x4A, 0x53, 0x65, 0x73};
  for (int piece = 0; piece < 8; ++piece) {
    EXPECT_THAT(QuarterFrame(kTime, piece),
                ElementsAre(0xF1, kExpected[piece]));
  }
  EXPECT_EQ(FrameNumber(kTime), ((21 * 60 + 58) * 60 + 37) * 25 + 20);
}

}  // namespace
}  // namespace wsc_server::midi

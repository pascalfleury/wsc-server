#include "src/midi/midi.h"

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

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

TEST(MidiDecodeTest, ReadsWhatTheEncoderWrites) {
  for (const Kind kind : {Kind::kNote, Kind::kControlChange}) {
    EXPECT_EQ(Decode(ChannelMessage(kind, 16, 60, 100)),
              Event(ChannelEvent{
                  .kind = kind, .channel = 16, .number = 60, .value = 100}));
  }
  EXPECT_EQ(Decode(ChannelMessage(Kind::kProgramChange, 1, 5, 0)),
            Event(ChannelEvent{.kind = Kind::kProgramChange,
                               .channel = 1,
                               .number = 5,
                               .value = 0}));
  EXPECT_EQ(
      Decode(ShowControl(3, MscFormat::kSound, MscCommand::kGoOff, "4.2", "1")),
      Event(ShowControlEvent{.device_id = 3,
                             .format = MscFormat::kSound,
                             .command = MscCommand::kGoOff,
                             .cue = "4.2",
                             .list = "1"}));
}

TEST(MidiDecodeTest, ReadsTheOtherFormsDevicesSend) {
  EXPECT_EQ(Decode(Bytes{0x82, 60, 64}),  // note off with a release velocity
            Event(ChannelEvent{
                .kind = Kind::kNote, .channel = 3, .number = 60, .value = 0}));
  const ShowControlEvent go = {.device_id = 1,
                               .format = MscFormat::kLighting,
                               .command = MscCommand::kGo,
                               .cue = "",
                               .list = ""};
  EXPECT_EQ(Decode(Bytes{0xF0, 0x7F, 1, 2, 1, 1, 0xF7}), Event(go));
  // A timed GO for cue 7, with a cue path after the empty list.
  ShowControlEvent timed = go;
  timed.cue = "7";
  EXPECT_EQ(Decode(Bytes{0xF0, 0x7F, 1, 2, 1, 4, 0, 0, 3, 0, 0, '7', 0, 0, '9',
                         0xF7}),
            Event(timed));
}

TEST(MidiDecodeTest, IgnoresTheRest) {
  for (const Bytes& message : std::vector<Bytes>{
           {},
           {0x90},
           {0x90, 60},
           {0x90, 60, 0x80},
           {0xE0, 0, 64},  // pitch bend
           {0xF8},         // clock
           {0xF1, 0x20},   // MTC
           {0xF0, 0xF7},
           {0xF0, 0x7E, 1, 2, 1, 1, 0xF7},          // not real-time
           {0xF0, 0x7F, 1, 2, 1, 1, '7'},           // no end
           {0xF0, 0x7F, 1, 2, 1, 0x26, 0xF7},       // an unknown command
           {0xF0, 0x7F, 1, 2, 1, 4, 0, 0, 0xF7},    // a cut time
           {0xF0, 0x7F, 1, 2, 1, 1, 'A', 0xF7}}) {  // no cue number
    EXPECT_EQ(Decode(message), std::nullopt) << testing::PrintToString(message);
  }
}

TEST(MidiIdentityTest, AsksEveryDevice) {
  EXPECT_THAT(IdentityRequest(), ElementsAre(0xF0, 0x7E, 0x7F, 6, 1, 0xF7));
}

TEST(MidiIdentityTest, ReadsShortAndLongManufacturerIds) {
  // Yamaha has a one-byte ID.
  EXPECT_EQ(DecodeIdentity(Bytes{0xF0, 0x7E, 0x7F, 6, 2, 0x43, 0, 0x41, 0x46, 1,
                                 0, 0, 0, 1, 0xF7}),
            (Identity{.manufacturer = {0x43},
                      .family = 0x41 << 7,
                      .model = (1 << 7) | 0x46,
                      .version = {0, 0, 0, 1}}));
  EXPECT_EQ(DecodeIdentity(Bytes{0xF0, 0x7E, 3, 6, 2, 0, 0x20, 0x29, 1, 0, 2, 0,
                                 1, 2, 3, 4, 0xF7}),
            (Identity{.manufacturer = {0, 0x20, 0x29},
                      .family = 1,
                      .model = 2,
                      .version = {1, 2, 3, 4}}));
}

TEST(MidiIdentityTest, IgnoresTheRest) {
  const Bytes reply = {0xF0, 0x7E, 3, 6, 2, 0, 0x20, 0x29, 1,
                       0,    2,    0, 1, 2, 3, 4,    0xF7};
  for (size_t size = 0; size < reply.size(); ++size) {
    Bytes cut(reply.begin(), reply.begin() + static_cast<ptrdiff_t>(size));
    EXPECT_EQ(DecodeIdentity(cut), std::nullopt) << size;
    if (size == 0) continue;
    cut.back() = 0xF7;
    EXPECT_EQ(DecodeIdentity(cut), std::nullopt) << size;
  }
  EXPECT_EQ(DecodeIdentity(IdentityRequest()), std::nullopt);
  Bytes bad = reply;
  bad[8] = 0x80;  // no data byte
  EXPECT_EQ(DecodeIdentity(bad), std::nullopt);
}

}  // namespace
}  // namespace wsc_server::midi

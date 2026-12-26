#include "src/usb_dmx/codec/enttec_pro.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server::usb_dmx::pro {
namespace {

using ::testing::ElementsAre;
using ::testing::ElementsAreArray;

std::vector<uint8_t> Encoded(uint8_t label, std::span<const uint8_t> data) {
  std::array<uint8_t, kMaxMessageSize> out{};
  out.fill(0xAA);
  const size_t size = EncodeMessage(label, data, out).value();
  return {out.begin(), out.begin() + static_cast<ptrdiff_t>(size)};
}

TEST(EnttecProTest, EncodesALabelRequest) {
  EXPECT_THAT(Encoded(kDmxKingPortCount, {}),
              ElementsAre(0x7E, 0x63, 0x00, 0x00, 0xE7));
  EXPECT_THAT(
      Encoded(kSetApiKey, kMk2ApiKey),
      ElementsAre(0x7E, 0x0D, 0x04, 0x00, 0xAD, 0x88, 0xD0, 0xC8, 0xE7));
}

TEST(EnttecProTest, EncodesDmxWithTheStartCode) {
  std::array<uint8_t, kMaxMessageSize> out{};
  constexpr std::array<uint8_t, 2> kSlots = {1, 2};
  const size_t size = EncodeDmx(kSendDmx, kSlots, out).value();
  // Filled up to 24 slots.
  std::vector<uint8_t> expected = {0x7E, 0x06, 25, 0x00, 0x00, 1, 2};
  expected.resize(5 + 24);
  expected.push_back(0xE7);
  EXPECT_THAT(std::span(out).first(size), ElementsAreArray(expected));
  EXPECT_EQ(EncodeDmx(kSendDmxPort2, kSlots, out).value(), size);
  EXPECT_EQ(out[1], 0xA9);
  EXPECT_EQ(EncodeDmx(kDmxKingSendDmx + 1, kSlots, out).value(), size);
  EXPECT_EQ(out[1], 0x65);
}

TEST(EnttecProTest, AFullUniverseHasA513ByteLength) {
  std::array<uint8_t, kMaxMessageSize> out{};
  const std::vector<uint8_t> slots(512, 7);
  EXPECT_EQ(EncodeDmx(kSendDmx, slots, out).value(), 518u);
  EXPECT_EQ(out[2], 0x01);  // 513 = 0x0201
  EXPECT_EQ(out[3], 0x02);
  EXPECT_FALSE(EncodeDmx(kSendDmx, std::vector<uint8_t>(513), out).ok());
  EXPECT_FALSE(EncodeDmx(kSendDmx, slots, std::span(out).first(517)).ok());
}

TEST(ProReaderTest, JoinsMessagesSplitAcrossReads) {
  ProReader reader;
  constexpr std::array<uint8_t, 3> kFirst = {0x7E, 0x63, 0x01};
  constexpr std::array<uint8_t, 4> kSecond = {0x00, 0x04, 0xE7, 0x7E};
  reader.Append(kFirst);
  EXPECT_FALSE(reader.Next().has_value());
  reader.Append(kSecond);
  EXPECT_EQ(reader.Next(), (Message{.label = 0x63, .data = {4}}));
  EXPECT_FALSE(reader.Next().has_value());  // 0x7E alone: wait for more
}

TEST(ProReaderTest, SplitsJoinedMessages) {
  ProReader reader;
  constexpr std::array<uint8_t, 11> kTwo = {0x7E, 0x63, 0x01, 0x00, 0x02, 0xE7,
                                            0x7E, 0x0A, 0x00, 0x00, 0xE7};
  reader.Append(kTwo);
  EXPECT_EQ(reader.Next(), (Message{.label = 0x63, .data = {2}}));
  EXPECT_EQ(reader.Next(), (Message{.label = 0x0A, .data = {}}));
  EXPECT_FALSE(reader.Next().has_value());
}

TEST(ProReaderTest, SkipsGarbageAndBrokenMessages) {
  ProReader reader;
  constexpr std::array<uint8_t, 17> kBytes = {
      0x12, 0x34,                          // garbage
      0x7E, 0x06, 0xFF, 0xFF,              // length beyond kMaxData
      0x7E, 0x06, 0x01, 0x00, 0x05, 0x00,  // no 0xE7 where it belongs
      0x7E, 0x4E, 0x00, 0x00, 0xE7};
  reader.Append(kBytes);
  EXPECT_EQ(reader.Next(), (Message{.label = 0x4E, .data = {}}));
  EXPECT_FALSE(reader.Next().has_value());
}

TEST(DmxKingTest, Identity) {
  constexpr std::array<uint8_t, 9> kReply = {0x6B, 0x6A, 'D', 'M', 'X',
                                             'k',  'i',  'n', 'g'};
  const auto identity = ParseDmxKingIdentity(kReply);
  ASSERT_TRUE(identity.ok());
  EXPECT_EQ(identity->id, kDmxKingEstaId);
  EXPECT_EQ(identity->name, "DMXking");
  constexpr std::array<uint8_t, 2> kNoName = {0x6B, 0x6A};
  EXPECT_FALSE(ParseDmxKingIdentity(kNoName).ok());
}

TEST(DmxKingTest, PortsWithTheirDirectionBitClearAreOutputs) {
  constexpr std::array<uint8_t, 1> kCount = {4};
  EXPECT_EQ(ParseDmxKingPortCount(kCount).value(), 4);
  EXPECT_FALSE(ParseDmxKingPortCount({}).ok());
  constexpr std::array<uint8_t, 4> kPort2IsInput = {0b0010, 0, 0, 0};
  EXPECT_THAT(ParseDmxKingOutputs(kPort2IsInput, 4).value(),
              ElementsAreArray({0, 2, 3}));
  constexpr std::array<uint8_t, 3> kShort = {0, 0, 0};
  EXPECT_FALSE(ParseDmxKingOutputs(kShort, 4).ok());
}

}  // namespace
}  // namespace wsc_server::usb_dmx::pro

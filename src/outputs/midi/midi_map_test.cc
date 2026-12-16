#include "src/outputs/midi/midi_map.h"

#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <vector>

#include "absl/status/statusor.h"
#include "gtest/gtest.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/midi/midi.h"

namespace wsc_server {
namespace {

using midi::Kind;

std::optional<int> Value(wsc::ValueType type, const std::vector<uint8_t>& bytes,
                         Kind kind = Kind::kControlChange) {
  const absl::StatusOr<uint8_t> value =
      ToMidiValue({.address = {}, .type = type, .value = bytes}, kind);
  return value.ok() ? std::optional<int>(*value) : std::nullopt;
}

std::vector<uint8_t> Float(float value) {
  const auto bits = std::bit_cast<uint32_t>(value);
  return {static_cast<uint8_t>(bits >> 24),
          static_cast<uint8_t>((bits >> 16) & 0xFF),
          static_cast<uint8_t>((bits >> 8) & 0xFF),
          static_cast<uint8_t>(bits & 0xFF)};
}

TEST(MidiMapTest, ConvertsValues) {
  using enum wsc::ValueType;
  EXPECT_EQ(Value(kU8, {127}), 127);
  EXPECT_EQ(Value(kU8, {128}), std::nullopt);
  EXPECT_EQ(Value(kU16, {1, 0}), std::nullopt);
  EXPECT_EQ(Value(kI8, {0xFF}), std::nullopt);  // -1
  EXPECT_EQ(Value(kU64, std::vector<uint8_t>(8, 0xFF)), std::nullopt);
  EXPECT_EQ(Value(kF32, Float(0)), 0);
  EXPECT_EQ(Value(kF32, Float(0.5F)), 64);
  EXPECT_EQ(Value(kF32, Float(1)), 127);
  EXPECT_EQ(Value(kF32, Float(1.01F)), std::nullopt);
  EXPECT_EQ(Value(kF32, {0x7F, 0xC0, 0, 0}), std::nullopt);  // NaN
  EXPECT_EQ(Value(kBool, {1}), 127);
  EXPECT_EQ(Value(kBool, {0}), 0);
  EXPECT_EQ(Value(kString, {'5'}), std::nullopt);
  EXPECT_EQ(Value(kU8, {5}, Kind::kProgramChange), 5);
  EXPECT_EQ(Value(kF32, Float(0.5F), Kind::kProgramChange), std::nullopt);
}

TEST(MidiMapTest, TakesTheChannelBeforeTheNumber) {
  const ChannelTarget both = {
      .kind = Kind::kNote, .channel = std::nullopt, .number = std::nullopt};
  const auto target = Resolve(both, std::array<uint16_t, 2>{16, 127});
  ASSERT_TRUE(target.ok()) << target.status();
  EXPECT_EQ(target->channel, 16);
  EXPECT_EQ(target->number, 127);
  EXPECT_FALSE(Resolve(both, std::array<uint16_t, 2>{0, 1}).ok());
  EXPECT_FALSE(Resolve(both, std::array<uint16_t, 2>{17, 1}).ok());
  EXPECT_FALSE(Resolve(both, std::array<uint16_t, 2>{1, 128}).ok());
  EXPECT_FALSE(Resolve(both, std::array<uint16_t, 1>{1}).ok());
}

TEST(MidiMapTest, TakesTheListBeforeTheCue) {
  const auto target = Resolve(MscTarget{.format = midi::MscFormat::kAll,
                                        .list = "{index}",
                                        .cue = "{index}.5"},
                              std::array<uint16_t, 2>{3, 42});
  ASSERT_TRUE(target.ok()) << target.status();
  EXPECT_EQ(target->list, "3");
  EXPECT_EQ(target->cue, "42.5");
}

TEST(MidiMapTest, ConvertsTimecode) {
  const auto mtc = [](uint8_t h, uint8_t m, uint8_t s, uint8_t f, uint8_t r) {
    return ToMtc(
        {.hours = h, .minutes = m, .seconds = s, .frames = f, .rate = r});
  };
  EXPECT_EQ(mtc(1, 2, 3, 24, 25).value().rate, midi::MtcRate::k25);
  EXPECT_EQ(mtc(1, 2, 3, 59, 60).value(), mtc(1, 2, 3, 29, 30).value());
  EXPECT_FALSE(mtc(1, 2, 3, 25, 25).ok());
  EXPECT_FALSE(mtc(24, 0, 0, 0, 25).ok());
  EXPECT_FALSE(mtc(0, 60, 0, 0, 25).ok());
  EXPECT_FALSE(mtc(0, 0, 60, 0, 25).ok());
  EXPECT_FALSE(mtc(0, 0, 0, 0, 50).ok());
}

}  // namespace
}  // namespace wsc_server

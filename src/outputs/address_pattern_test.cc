#include "src/outputs/address_pattern.h"

#include <optional>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/address.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::Optional;
using wsc::Segment;

constexpr uint8_t kLighting = 0x01;
constexpr uint8_t kVideo = 0x03;
constexpr uint8_t kLayer = 0x10;
constexpr uint8_t kClip = 0x18;
constexpr uint8_t kCue = 0x19;

std::optional<AddressPattern::Indices> Match(
    std::string_view pattern, const std::vector<Segment>& address) {
  const absl::StatusOr<AddressPattern> parsed = AddressPattern::Parse(pattern);
  EXPECT_TRUE(parsed.ok()) << parsed.status();
  return parsed.ok() ? parsed->Match(address) : std::nullopt;
}

TEST(AddressPatternTest, IndexMatchesAnyIndexAndGivesItsValue) {
  EXPECT_THAT(
      Match("lighting.cue.INDEX", {Segment::Token(kLighting),
                                   Segment::Token(kCue), Segment::Index(42)}),
      Optional(ElementsAre(42)));
  EXPECT_THAT(
      Match("video.layer.INDEX.clip.INDEX",
            {Segment::Token(kVideo), Segment::Token(kLayer), Segment::Index(1),
             Segment::Token(kClip), Segment::Index(700)}),
      Optional(ElementsAre(1, 700)));
}

TEST(AddressPatternTest, OtherPartsHaveToBeTheSame) {
  const std::vector<Segment> cue_42 = {
      Segment::Token(kLighting), Segment::Token(kCue), Segment::Index(42)};
  EXPECT_THAT(Match("lighting.cue.42", cue_42), Optional(IsEmpty()));
  EXPECT_EQ(Match("lighting.cue.43", cue_42), std::nullopt);
  EXPECT_EQ(Match("audio.cue.42", cue_42), std::nullopt);
  EXPECT_EQ(Match("lighting.cue", cue_42), std::nullopt);
  EXPECT_EQ(Match("lighting.cue.INDEX.fade", cue_42), std::nullopt);
}

TEST(AddressPatternTest, MatchesCustomTextButNotAsAnIndex) {
  const auto custom = [](std::string_view text) {
    return std::vector<Segment>{Segment::Token(kLighting),
                                Segment::Custom(text)};
  };
  EXPECT_THAT(Match("lighting.house_lights_on", custom("house_lights_on")),
              Optional(IsEmpty()));
  EXPECT_EQ(Match("lighting.INDEX", custom("INDEX")), std::nullopt);
  EXPECT_EQ(Match("lighting.INDEX", custom("42")), std::nullopt);
}

TEST(AddressPatternTest, RejectsPatternsThatNoAddressMatches) {
  for (const std::string_view text : {"", "cue.INDEX", "INDEX", "lighting..cue",
                                      "lighting.cue.", "Lighting.cue"}) {
    EXPECT_FALSE(AddressPattern::Parse(text).ok()) << text;
  }
}

TEST(AddressPatternTest, MatchesAndFillsDotNotation) {
  const AddressPattern pattern =
      AddressPattern::Parse("lighting.group.INDEX.cue.INDEX").value();
  const AddressPattern::Indices indices =
      pattern.MatchText("lighting.group.3.cue.65535")
          .value_or(AddressPattern::Indices{});
  EXPECT_THAT(indices, testing::ElementsAre(3, 65535));
  EXPECT_EQ(pattern.Fill(indices), "lighting.group.3.cue.65535");
  EXPECT_FALSE(pattern.MatchText("lighting.group.3.cue.65536"));
  EXPECT_FALSE(pattern.MatchText("lighting.group.3.cue.x"));
  EXPECT_FALSE(pattern.MatchText("lighting.group.3.cue."));
  EXPECT_FALSE(pattern.MatchText("lighting.group.3.cue"));
  EXPECT_FALSE(pattern.MatchText("audio.group.3.cue.1"));
}

}  // namespace
}  // namespace wsc_server

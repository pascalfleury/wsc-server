#include "src/outputs/target_map.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/types.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;

TEST(TargetMapTest, MatchesWhatFillTemplateWrote) {
  constexpr std::string_view kTemplate = "/a/{index}/b{index}/{action}/c";
  const std::array<uint16_t, 2> values = {7, 65535};
  for (const wsc::CueAction action : kCueActions) {
    std::string filled;
    std::span<const uint16_t> indices = values;
    FillTemplate(kTemplate, indices, ActionName(action), filled);
    const TemplateFields fields =
        MatchTemplate(kTemplate, filled).value_or(TemplateFields{});
    EXPECT_THAT(fields.indices, ElementsAre(7, 65535));
    EXPECT_EQ(fields.action, action);
  }
}

TEST(TargetMapTest, MatchesNothingElse) {
  EXPECT_TRUE(MatchTemplate("/a", "/a"));
  EXPECT_FALSE(MatchTemplate("/a", "/a/"));
  EXPECT_FALSE(MatchTemplate("/a/b", "/a"));
  EXPECT_FALSE(MatchTemplate("/{index}", "/"));
  EXPECT_FALSE(MatchTemplate("/{index}", "/x"));
  EXPECT_FALSE(MatchTemplate("/{index}", "/65536"));
  EXPECT_FALSE(MatchTemplate("/{index}", "/1x"));
  EXPECT_FALSE(MatchTemplate("/{action}", "/go"));
  EXPECT_FALSE(MatchTemplate("", "x"));
}

}  // namespace
}  // namespace wsc_server

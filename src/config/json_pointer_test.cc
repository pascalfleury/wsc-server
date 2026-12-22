#include "src/config/json_pointer.h"

#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server::config {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;

TEST(JsonPointerTest, ParsesAndFormatsWithEscapes) {
  EXPECT_THAT(ParsePointer("").value(), IsEmpty());
  EXPECT_THAT(ParsePointer("/outputs/artnet").value(),
              ElementsAre("outputs", "artnet"));
  const Pointer odd = ParsePointer("/a~1b/c~0d/").value();
  EXPECT_THAT(odd, ElementsAre("a/b", "c~d", ""));
  EXPECT_EQ(FormatPointer(odd), "/a~1b/c~0d/");
}

TEST(JsonPointerTest, RejectsMalformedPointers) {
  EXPECT_FALSE(ParsePointer("outputs").ok());
  EXPECT_FALSE(ParsePointer("/a~2").ok());
  EXPECT_FALSE(ParsePointer("/a~").ok());
  EXPECT_FALSE(ParsePointer("/a/\xff").ok());   // not UTF-8
  EXPECT_FALSE(ParsePointer("/\xc3").ok());     // cut short
  EXPECT_TRUE(ParsePointer("/\xc3\xa9").ok());  // é
}

TEST(JsonPointerTest, FindsObjectMembersOnly) {
  const Json tree = {{"a", {{"b", 1}}}, {"list", {1, 2}}};
  ASSERT_NE(Find(tree, ParsePointer("/a/b").value()), nullptr);
  EXPECT_EQ(*Find(tree, ParsePointer("/a/b").value()), 1);
  EXPECT_EQ(Find(tree, ParsePointer("/a/c").value()), nullptr);
  EXPECT_EQ(Find(tree, ParsePointer("/list/0").value()), nullptr);
  EXPECT_EQ(Find(tree, {}), &tree);
}

TEST(JsonPointerTest, MakeCreatesObjectsOnTheWay) {
  Json tree = {{"a", 5}};
  Make(tree, ParsePointer("/a/b/c").value()) = true;
  EXPECT_EQ(tree, Json({{"a", {{"b", {{"c", true}}}}}}));
}

}  // namespace
}  // namespace wsc_server::config

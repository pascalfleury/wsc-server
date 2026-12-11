#include "src/config/merge_patch.h"

#include "gtest/gtest.h"

namespace wsc_server::config {
namespace {

// Applying the diff to `from` gives `to`.
void ExpectRoundTrip(const Json& from, const Json& to) {
  Json patched = from;
  patched.merge_patch(MergeDiff(from, to));
  EXPECT_EQ(patched, to) << from.dump() << " -> " << to.dump();
}

TEST(MergeDiffTest, PatchesOnlyWhatChanged) {
  const Json from = {{"a", 1}, {"b", {{"c", 2}, {"d", 3}}}, {"e", {1, 2}}};
  const Json to = {{"a", 1}, {"b", {{"c", 2}, {"d", 4}}}, {"e", {1}}};
  EXPECT_EQ(MergeDiff(from, to), Json({{"b", {{"d", 4}}}, {"e", {1}}}));
  ExpectRoundTrip(from, to);
}

TEST(MergeDiffTest, RemovedKeysBecomeNullAndAddedKeysTheirValue) {
  const Json from = {{"gone", 1}, {"kept", true}};
  const Json to = {{"kept", true}, {"new", {{"x", 1}}}};
  EXPECT_EQ(MergeDiff(from, to),
            Json({{"gone", nullptr}, {"new", {{"x", 1}}}}));
  ExpectRoundTrip(from, to);
}

TEST(MergeDiffTest, NoChangeIsAnEmptyPatchAndOtherValuesAreReplaced) {
  EXPECT_EQ(MergeDiff({{"a", 1}}, {{"a", 1}}), Json::object());
  EXPECT_EQ(MergeDiff({{"a", 1}}, 5), Json(5));
  ExpectRoundTrip(Json::array(), {{"a", 1}});
}

}  // namespace
}  // namespace wsc_server::config

#include "src/shaping/universe_merge.h"

#include <cstdint>
#include <optional>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "src/shaping/source_id.h"

namespace wsc_server {
namespace {

using ::testing::Each;
using ::testing::ElementsAre;
using ::testing::Optional;

constexpr SourceId kA{1};
constexpr SourceId kB{2};
constexpr SourceId kC{3};

std::vector<uint8_t> Values(std::initializer_list<uint8_t> v) { return v; }

TEST(UniverseMergeTest, StartsEmpty) {
  const UniverseMerge merge({});
  EXPECT_TRUE(merge.empty());
  EXPECT_EQ(merge.priority(), 0);
  EXPECT_EQ(merge.Merged().size, 512u);
  EXPECT_THAT(merge.Merged().channels(), Each(0));
}

TEST(UniverseMergeTest, EqualPrioritiesMergeHighestValuePerChannel) {
  UniverseMerge merge({});
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({10, 200, 0})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({50, 20, 7})).ok());
  EXPECT_THAT(merge.Merged().channels().first(4), ElementsAre(50, 200, 7, 0));
}

TEST(UniverseMergeTest, HigherPriorityWinsOutright) {
  UniverseMerge merge({});
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({255, 255})).ok());
  ASSERT_TRUE(merge.Apply(kB, 150, 1, Values({1})).ok());
  EXPECT_EQ(merge.priority(), 150);
  // kA's channel 2 is not merged in: kB alone owns the universe.
  EXPECT_THAT(merge.Merged().channels().first(2), ElementsAre(1, 0));
}

TEST(UniverseMergeTest, SourceKeepsItsLatestPriority) {
  UniverseMerge merge({});
  ASSERT_TRUE(merge.Apply(kA, 150, 1, Values({1})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({2})).ok());
  ASSERT_TRUE(merge.Apply(kA, 50, 1, Values({3})).ok());
  EXPECT_EQ(merge.priority(), 100);
  EXPECT_THAT(merge.Merged().channels().first(1), ElementsAre(2));
}

TEST(UniverseMergeTest, LtpTakesTheLatestWritePerChannel) {
  UniverseMerge merge({.arbitration = Arbitration::kPriorityLtp});
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({200, 200, 200})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 2, Values({5})).ok());
  ASSERT_TRUE(merge.Apply(kC, 100, 3, Values({9})).ok());
  ASSERT_TRUE(merge.Apply(kA, 100, 3, Values({100})).ok());
  EXPECT_THAT(merge.Merged().channels().first(3), ElementsAre(200, 5, 100));
}

TEST(UniverseMergeTest, RemovedSourceLeavesTheMergeAtOnce) {
  UniverseMerge merge({});
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({255})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({10})).ok());
  EXPECT_TRUE(merge.Remove(kA));
  EXPECT_FALSE(merge.Remove(kA));
  EXPECT_THAT(merge.Merged().channels().first(1), ElementsAre(10));
  EXPECT_TRUE(merge.Remove(kB));
  EXPECT_TRUE(merge.empty());
}

TEST(UniverseMergeTest, PartialFramesEndAtTheLargestWinningExtent) {
  UniverseMerge merge({.partial_dmx = true});
  ASSERT_TRUE(merge.Apply(kA, 100, 50, std::vector<uint8_t>(75, 9)).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({1, 2})).ok());
  EXPECT_EQ(merge.Merged().size, 124u);
  ASSERT_TRUE(merge.Remove(kA));
  EXPECT_EQ(merge.Merged().size, 2u);  // shrinks with the lost source
}

TEST(UniverseMergeTest, RefusesASourceBeyondTheLimit) {
  UniverseMerge merge({.max_sources = 2});
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({1})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({2})).ok());
  EXPECT_THAT(wsc::GetErrorCode(merge.Apply(kC, 100, 1, Values({3}))),
              Optional(wsc::ErrorCode::kConfigError));
  EXPECT_TRUE(merge.Apply(kA, 100, 1, Values({4})).ok());  // known source
}

TEST(UniverseMergeTest, BadSliceChangesNothing) {
  UniverseMerge merge({.max_sources = 1});
  EXPECT_THAT(wsc::GetErrorCode(merge.Apply(kA, 100, 512, Values({1, 2}))),
              Optional(wsc::ErrorCode::kValidationFailed));
  EXPECT_TRUE(merge.empty());
  EXPECT_TRUE(merge.Apply(kB, 100, 1, {}).ok());  // empty: no source either
  EXPECT_TRUE(merge.empty());
}

}  // namespace
}  // namespace wsc_server

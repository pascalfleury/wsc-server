#include "src/shaping/universe_merge.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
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

// The levels of channels 1 to `count`.
std::vector<uint8_t> First(size_t count, const UniverseFrame& frame) {
  return {frame.data.begin(), frame.data.begin() + count};
}

TEST(UniverseMergeTest, StartsEmpty) {
  const UniverseMerge merge({});
  EXPECT_TRUE(merge.empty());
  EXPECT_EQ(merge.priority(), 0);
  EXPECT_EQ(merge.Merged().extent, 0u);
  EXPECT_THAT(merge.Merged().data, Each(0));
}

TEST(UniverseMergeTest, EqualPrioritiesMergeHighestValuePerChannel) {
  UniverseMerge merge({});
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({10, 200, 0})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({50, 20, 7})).ok());
  EXPECT_THAT(First(4, merge.Merged()), ElementsAre(50, 200, 7, 0));
}

TEST(UniverseMergeTest, HigherPriorityWinsOutright) {
  UniverseMerge merge({});
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({255, 255})).ok());
  ASSERT_TRUE(merge.Apply(kB, 150, 1, Values({1})).ok());
  EXPECT_EQ(merge.priority(), 150);
  // kA's channel 2 is not merged in: kB alone owns the universe.
  EXPECT_THAT(First(2, merge.Merged()), ElementsAre(1, 0));
}

TEST(UniverseMergeTest, SourceKeepsItsLatestPriority) {
  UniverseMerge merge({});
  ASSERT_TRUE(merge.Apply(kA, 150, 1, Values({1})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({2})).ok());
  ASSERT_TRUE(merge.Apply(kA, 50, 1, Values({3})).ok());
  EXPECT_EQ(merge.priority(), 100);
  EXPECT_THAT(First(1, merge.Merged()), ElementsAre(2));
}

TEST(UniverseMergeTest, LtpTakesTheLatestWritePerChannel) {
  UniverseMerge merge({.arbitration = Arbitration::kPriorityLtp, .ranges = {}});
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({200, 200, 200})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 2, Values({5})).ok());
  ASSERT_TRUE(merge.Apply(kC, 100, 3, Values({9})).ok());
  ASSERT_TRUE(merge.Apply(kA, 100, 3, Values({100})).ok());
  EXPECT_THAT(First(3, merge.Merged()), ElementsAre(200, 5, 100));
}

TEST(UniverseMergeTest, RemovedSourceLeavesTheMergeAtOnce) {
  UniverseMerge merge({});
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({255})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({10})).ok());
  EXPECT_TRUE(merge.Remove(kA));
  EXPECT_FALSE(merge.Remove(kA));
  EXPECT_THAT(First(1, merge.Merged()), ElementsAre(10));
  EXPECT_TRUE(merge.Remove(kB));
  EXPECT_TRUE(merge.empty());
}

TEST(UniverseMergeTest, TheExtentIsTheLargestOfTheWinners) {
  UniverseMerge merge({.ranges = {}});
  ASSERT_TRUE(merge.Apply(kA, 100, 50, std::vector<uint8_t>(75, 9)).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({1, 2})).ok());
  EXPECT_EQ(merge.Merged().extent, 124u);
  ASSERT_TRUE(merge.Remove(kA));
  EXPECT_EQ(merge.Merged().extent, 2u);  // shrinks with the lost source
}

TEST(UniverseMergeTest, RefusesASourceBeyondTheLimit) {
  UniverseMerge merge({.max_sources = 2, .ranges = {}});
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({1})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({2})).ok());
  EXPECT_THAT(wsc::GetErrorCode(merge.Apply(kC, 100, 1, Values({3}))),
              Optional(wsc::ErrorCode::kConfigError));
  EXPECT_TRUE(merge.Apply(kA, 100, 1, Values({4})).ok());  // known source
}

TEST(UniverseMergeTest, BadSliceChangesNothing) {
  UniverseMerge merge({.max_sources = 1, .ranges = {}});
  EXPECT_THAT(wsc::GetErrorCode(merge.Apply(kA, 100, 512, Values({1, 2}))),
              Optional(wsc::ErrorCode::kValidationFailed));
  EXPECT_TRUE(merge.empty());
  EXPECT_TRUE(merge.Apply(kB, 100, 1, {}).ok());  // empty: no source either
  EXPECT_TRUE(merge.empty());
}

UniverseMerge::Config WithRanges(RangeTable ranges) {
  UniverseMerge::Config config;
  config.ranges = std::move(ranges);
  return config;
}

ChannelRange Range(uint16_t first, uint16_t last, ChannelRange::Merge merge,
                   RangeLoss on_loss = RangeLoss::kHold,
                   std::vector<uint8_t> safe_value = {}) {
  return {.first = first,
          .last = last,
          .merge = merge,
          .on_loss = on_loss,
          .safe_value = std::move(safe_value)};
}

TEST(UniverseMergeTest, RangesMergeEachByTheirOwnMode) {
  // Channel 1 HTP (outside the table), 2 LTP.
  UniverseMerge merge(WithRanges({Range(2, 2, ChannelRange::Merge::kLtp)}));
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({200, 200})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({10, 10})).ok());
  EXPECT_THAT(First(2, merge.Merged()), ElementsAre(200, 10));
}

TEST(UniverseMergeTest, ExclusiveRangePlaysOnlyItsOwner) {
  UniverseMerge merge(
      WithRanges({Range(2, 3, ChannelRange::Merge::kExclusive)}));
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({1, 10, 10})).ok());
  // Equal priority: the first writer keeps the range; channel 1 merges.
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({50, 99, 99})).ok());
  EXPECT_THAT(First(3, merge.Merged()), ElementsAre(50, 10, 10));
  // A higher priority takes it over.
  ASSERT_TRUE(merge.Apply(kC, 150, 2, Values({70})).ok());
  EXPECT_THAT(First(3, merge.Merged()), ElementsAre(0, 70, 0));
}

TEST(UniverseMergeTest, LostOwnerLocksTheRangeUntilReleased) {
  UniverseMerge merge(WithRanges({Range(1, 2, ChannelRange::Merge::kExclusive,
                                        RangeLoss::kSafeValue, {5, 6})}));
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({1, 2})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 3, Values({9})).ok());
  ASSERT_TRUE(merge.Remove(kA));

  EXPECT_THAT(merge.Locks(),
              ElementsAre(LockedRange{1, 2, RangeLoss::kSafeValue, {5, 6}}));
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({7, 7, 9})).ok());  // ignored
  EXPECT_THAT(First(3, merge.Merged()), ElementsAre(5, 6, 9));

  EXPECT_FALSE(merge.Release(1, 3));
  ASSERT_TRUE(merge.Release(1, 2));
  EXPECT_THAT(First(3, merge.Merged()), ElementsAre(5, 6, 9));
  ASSERT_TRUE(merge.Apply(kB, 100, 1, Values({7, 7})).ok());
  EXPECT_THAT(First(3, merge.Merged()), ElementsAre(7, 7, 9));
  EXPECT_TRUE(merge.Locks().empty());
}

// A write that only touches locked channels is ignored as a whole: its
// higher priority must not take the rest of the universe.
TEST(UniverseMergeTest, AWriteToLockedChannelsOnlyIsNoSource) {
  UniverseMerge merge(WithRanges({Range(1, 2, ChannelRange::Merge::kExclusive,
                                        RangeLoss::kSafeValue, {5, 6})}));
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({1, 2})).ok());
  ASSERT_TRUE(merge.Apply(kB, 100, 3, Values({9, 9})).ok());
  ASSERT_TRUE(merge.Remove(kA));
  ASSERT_TRUE(merge.Apply(kC, 150, 1, Values({7, 7})).ok());  // ignored
  EXPECT_THAT(First(4, merge.Merged()), ElementsAre(5, 6, 9, 9));
  EXPECT_EQ(merge.priority(), 100);
}

TEST(UniverseMergeTest, LossFrameAppliesEachRangesLossAction) {
  UniverseMerge merge(WithRanges(
      {Range(1, 1, ChannelRange::Merge::kHtp, RangeLoss::kSafeValue, {40}),
       Range(3, 3, ChannelRange::Merge::kExclusive, RangeLoss::kHold)}));
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({1, 2, 3})).ok());
  const UniverseFrame last = merge.Merged();
  ASSERT_TRUE(merge.Remove(kA));
  EXPECT_THAT(First(3, merge.LossFrame(last)), ElementsAre(40, 2, 3));
}

// The table changed at a restart: channel 2 is locked still, 3 is new.
TEST(UniverseMergeTest, ALockCoversPartOfAnExclusiveRange) {
  UniverseMerge::Config config =
      WithRanges({Range(2, 3, ChannelRange::Merge::kExclusive)});
  config.locks = {{1, 2, RangeLoss::kHold, {5, 6}}};
  UniverseMerge merge(std::move(config));
  ASSERT_TRUE(merge.Apply(kA, 100, 1, Values({9, 9, 9})).ok());
  EXPECT_THAT(First(3, merge.Merged()), ElementsAre(5, 6, 9));
  const UniverseFrame last = merge.Merged();
  ASSERT_TRUE(merge.Remove(kA));
  EXPECT_THAT(First(3, merge.LossFrame(last)), ElementsAre(5, 6, 9));
  EXPECT_THAT(merge.Locks(),
              ElementsAre(LockedRange{1, 2, RangeLoss::kHold, {5, 6}},
                          LockedRange{2, 3, RangeLoss::kHold, {6, 9}}));
}

}  // namespace
}  // namespace wsc_server

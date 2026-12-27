#include "src/shaping/universe_stream.h"

#include <cstdint>
#include <span>
#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/shaping/policy.h"
#include "src/shaping/range_locks.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_merge.h"
#include "testing/fake_value.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;

constexpr SourceId kA{1};
constexpr SourceId kB{2};
constexpr uint16_t kUniverse = 3;
const StreamName kName = {
    .output = "sacn", .where = "all", .universe = kUniverse};
const absl::Time kStart = absl::UnixEpoch();
const std::vector<uint8_t> kFull = {255};

UniverseStreamConfig Config(LossAction action) {
  UniverseStreamConfig config;
  config.policy = [](uint16_t universe) {
    const int ms = universe == kUniverse ? 25 : 50;
    return UniversePolicy{.rates = {.min_send_interval = absl::Milliseconds(ms),
                                    .keepalive_interval = absl::Seconds(1)},
                          .partial_dmx = false};
  };
  config.loss_action = action;
  return config;
}

uint8_t FirstChannel(const UniverseFrame* frame) {
  return frame == nullptr ? 0 : frame->data[0];
}

TEST(UniverseStreamTest, HasTheRatesOfItsUniverse) {
  for (const auto& [universe, ms] : {std::pair<uint16_t, int>{kUniverse, 25},
                                     std::pair<uint16_t, int>{4, 50}}) {
    UniverseStream stream(
        Config(LossAction::kHold),
        {.output = "sacn", .where = "all", .universe = universe});
    ASSERT_TRUE(stream.Apply(kA, 100, 1, kFull).ok());
    ASSERT_NE(stream.Poll(kStart), nullptr);
    ASSERT_TRUE(stream.Apply(kA, 100, 1, kFull).ok());
    EXPECT_EQ(stream.NextDeadline(), kStart + absl::Milliseconds(ms));
  }
}

// Also for the repeats of a stream that nobody writes any more.
TEST(UniverseStreamTest, SendsAllChannelsOrThoseThatWereWritten) {
  FakeValue<bool> partial(false);
  UniverseStreamConfig config = Config(LossAction::kHold);
  config.policy = [&](uint16_t /*universe*/) {
    return UniversePolicy{.rates = DmxRates(), .partial_dmx = partial};
  };
  UniverseStream stream(config, kName);
  ASSERT_TRUE(stream.Apply(kA, 100, 3, kFull).ok());
  const UniverseFrame* frame = stream.Poll(kStart);
  ASSERT_NE(frame, nullptr);
  EXPECT_EQ(stream.ChannelsOf(*frame).size(), 512u);
  partial.value = true;
  frame = stream.Poll(kStart + absl::Seconds(1));
  ASSERT_NE(frame, nullptr);
  EXPECT_THAT(stream.ChannelsOf(*frame), ElementsAre(0, 0, 255));
}

TEST(UniverseStreamTest, LostSourceIsDroppedFromTheNextFrame) {
  UniverseStream stream(Config(LossAction::kHold), kName);
  ASSERT_TRUE(stream.Apply(kA, 100, 1, kFull).ok());
  ASSERT_TRUE(stream.Apply(kB, 100, 1, std::vector<uint8_t>{10}).ok());
  EXPECT_EQ(FirstChannel(stream.Poll(kStart)), 255);

  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kRemaining);
  EXPECT_EQ(FirstChannel(stream.Poll(kStart + absl::Seconds(1))), 10);
  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kNotASource);
}

TEST(UniverseStreamTest, HoldKeepsRepeatingTheLastFrame) {
  UniverseStream stream(Config(LossAction::kHold), kName);
  ASSERT_TRUE(stream.Apply(kA, 120, 1, kFull).ok());
  ASSERT_NE(stream.Poll(kStart), nullptr);
  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kRemaining);
  EXPECT_EQ(stream.NextDeadline(), kStart + absl::Seconds(1));
  EXPECT_EQ(FirstChannel(stream.Poll(kStart + absl::Seconds(1))), 255);
  EXPECT_EQ(stream.priority(), 120);
}

TEST(UniverseStreamTest, ReleaseTellsTheCallerToStop) {
  UniverseStream stream(Config(LossAction::kRelease), kName);
  ASSERT_TRUE(stream.Apply(kA, 100, 1, kFull).ok());
  ASSERT_TRUE(stream.Apply(kB, 100, 1, kFull).ok());
  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kRemaining);
  EXPECT_EQ(stream.Remove(kB), UniverseStream::Removal::kReleased);
}

TEST(UniverseStreamTest, SafeValueRangeReplacesTheLastFrame) {
  UniverseStreamConfig config = Config(LossAction::kHold);
  config.ranges[kUniverse] = {{.first = 1,
                               .last = 1,
                               .merge = ChannelRange::Merge::kHtp,
                               .on_loss = RangeLoss::kSafeValue,
                               .safe_value = {7}}};
  UniverseStream stream(config, kName);
  ASSERT_TRUE(stream.Apply(kA, 100, 1, std::vector<uint8_t>{255, 9}).ok());
  ASSERT_NE(stream.Poll(kStart), nullptr);
  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kRemaining);
  const UniverseFrame* frame = stream.Poll(kStart + absl::Milliseconds(25));
  ASSERT_NE(frame, nullptr);
  EXPECT_THAT(std::span(frame->data).first(2), ElementsAre(7, 9));  // 2 holds
}

TEST(UniverseStreamTest, ReleaseWaitsForLockedRanges) {
  UniverseStreamConfig config = Config(LossAction::kRelease);
  config.ranges[kUniverse] = {{.first = 1,
                               .last = 1,
                               .merge = ChannelRange::Merge::kExclusive,
                               .on_loss = RangeLoss::kHold,
                               .safe_value = {}}};
  UniverseStream stream(config, kName);
  ASSERT_TRUE(stream.Apply(kA, 100, 1, kFull).ok());
  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kRemaining);
  EXPECT_THAT(stream.Locks(),
              ElementsAre(LockedRange{1, 1, RangeLoss::kHold, {255}}));
  EXPECT_TRUE(stream.Release(1, 1));
  EXPECT_TRUE(stream.Locks().empty());
}

// Nobody controls the universe any more; a write that is ignored must not
// put its other channels to 0.
TEST(UniverseStreamTest, AnIgnoredWriteKeepsTheHeldFrame) {
  UniverseStreamConfig config = Config(LossAction::kHold);
  config.ranges[kUniverse] = {{.first = 1,
                               .last = 1,
                               .merge = ChannelRange::Merge::kExclusive,
                               .on_loss = RangeLoss::kHold,
                               .safe_value = {}}};
  UniverseStream stream(config, kName);
  ASSERT_TRUE(stream.Apply(kA, 100, 1, std::vector<uint8_t>{5, 200}).ok());
  ASSERT_NE(stream.Poll(kStart), nullptr);
  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kRemaining);

  ASSERT_TRUE(stream.Apply(kB, 100, 1, std::vector<uint8_t>{9}).ok());
  const UniverseFrame* frame = stream.Poll(kStart + absl::Seconds(1));
  ASSERT_NE(frame, nullptr);
  EXPECT_THAT(std::span(frame->data).first(2), ElementsAre(5, 200));
  EXPECT_EQ(stream.priority(), 100);
}

// The stream of before a restart locked it; also the settings may have lost
// the range table since, as those of a fallback.
TEST(UniverseStreamTest, TellsWhenItIsHeldAndNoLongerIs) {
  int changes = 0;
  UniverseStreamConfig config;
  config.on_held = [&changes] { ++changes; };
  UniverseStream stream(config, {.output = "sacn", .where = "", .universe = 1});
  const std::vector<uint8_t> values = {1};
  ASSERT_TRUE(stream.Apply(SourceId{1}, 100, 1, values).ok());
  ASSERT_TRUE(stream.Apply(SourceId{2}, 100, 1, values).ok());
  stream.Remove(SourceId{1});
  EXPECT_EQ(changes, 0);  // a source is left
  stream.Remove(SourceId{2});
  EXPECT_EQ(changes, 1);
  ASSERT_TRUE(stream.Apply(SourceId{3}, 100, 1, values).ok());
  EXPECT_EQ(changes, 2);
  stream.Remove(SourceId{3});
  ASSERT_TRUE(stream.End());
  EXPECT_EQ(changes, 4);
  EXPECT_FALSE(stream.held());

  config.loss_action = LossAction::kRelease;
  UniverseStream released(config,
                          {.output = "sacn", .where = "", .universe = 2});
  ASSERT_TRUE(released.Apply(SourceId{1}, 100, 1, values).ok());
  released.Remove(SourceId{1});
  EXPECT_EQ(changes, 4);  // it was never held
}

TEST(UniverseStreamTest, StartsWithTheLocksOfItsName) {
  const RangeLock lock = {.stream = kName,
                          .range = {.first = 1,
                                    .last = 2,
                                    .on_loss = RangeLoss::kHold,
                                    .values = {5, 6}}};
  RangeLocks locks({lock});
  UniverseStreamConfig config = Config(LossAction::kHold);
  config.locks = &locks;
  StreamName elsewhere = kName;
  elsewhere.where = "10.0.0.7:5568";
  EXPECT_TRUE(UniverseStream(config, elsewhere).Locks().empty());

  UniverseStream stream(config, kName);
  EXPECT_EQ(stream.Poll(kStart), nullptr);  // sends nothing by itself
  ASSERT_TRUE(stream.Apply(kA, 100, 1, std::vector<uint8_t>{9, 9, 9}).ok());
  const UniverseFrame* frame = stream.Poll(kStart);
  ASSERT_NE(frame, nullptr);
  EXPECT_THAT(std::span(frame->data).first(3), ElementsAre(5, 6, 9));

  EXPECT_TRUE(stream.Release(1, 2));
  EXPECT_TRUE(locks.All().empty());
}

TEST(UniverseStreamTest, KeepsWhatItLocks) {
  RangeLocks locks;
  UniverseStreamConfig config = Config(LossAction::kHold);
  config.locks = &locks;
  config.ranges[kUniverse] = {{.first = 1,
                               .last = 1,
                               .merge = ChannelRange::Merge::kExclusive,
                               .on_loss = RangeLoss::kSafeValue,
                               .safe_value = {7}}};
  UniverseStream stream(config, kName);
  ASSERT_TRUE(stream.Apply(kA, 100, 1, kFull).ok());
  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kRemaining);
  EXPECT_THAT(locks.All(), ElementsAre(RangeLock{
                               kName, {1, 1, RangeLoss::kSafeValue, {7}}}));
}

}  // namespace
}  // namespace wsc_server

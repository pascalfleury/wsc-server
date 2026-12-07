#include "src/shaping/universe_stream.h"

#include <cstdint>
#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_merge.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;

constexpr SourceId kA{1};
constexpr SourceId kB{2};
const absl::Time kStart = absl::UnixEpoch();
const std::vector<uint8_t> kFull = {255};

UniverseStreamConfig Config(LossAction action) {
  UniverseStreamConfig config{
      .limits = {.min_send_interval = absl::Milliseconds(25),
                 .keepalive_interval = absl::Seconds(1)},
      .merge = {},
      .loss_action = action,
      .safe_value = {}};
  config.safe_value.data[0] = 7;
  config.safe_value.size = 512;
  return config;
}

uint8_t FirstChannel(const UniverseFrame* frame) {
  return frame == nullptr ? 0 : frame->data[0];
}

TEST(UniverseStreamTest, LostSourceIsDroppedFromTheNextFrame) {
  UniverseStream stream(Config(LossAction::kHold));
  ASSERT_TRUE(stream.Apply(kA, 100, 1, kFull).ok());
  ASSERT_TRUE(stream.Apply(kB, 100, 1, std::vector<uint8_t>{10}).ok());
  EXPECT_EQ(FirstChannel(stream.Poll(kStart)), 255);

  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kRemaining);
  EXPECT_EQ(FirstChannel(stream.Poll(kStart + absl::Seconds(1))), 10);
  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kNotASource);
}

TEST(UniverseStreamTest, HoldKeepsRepeatingTheLastFrame) {
  UniverseStream stream(Config(LossAction::kHold));
  ASSERT_TRUE(stream.Apply(kA, 120, 1, kFull).ok());
  ASSERT_NE(stream.Poll(kStart), nullptr);
  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kRemaining);
  EXPECT_EQ(stream.NextDeadline(), kStart + absl::Seconds(1));
  EXPECT_EQ(FirstChannel(stream.Poll(kStart + absl::Seconds(1))), 255);
  EXPECT_EQ(stream.priority(), 120);
}

TEST(UniverseStreamTest, ReleaseTellsTheCallerToStop) {
  UniverseStream stream(Config(LossAction::kRelease));
  ASSERT_TRUE(stream.Apply(kA, 100, 1, kFull).ok());
  ASSERT_TRUE(stream.Apply(kB, 100, 1, kFull).ok());
  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kRemaining);
  EXPECT_EQ(stream.Remove(kB), UniverseStream::Removal::kReleased);
}

TEST(UniverseStreamTest, SafeValueReplacesTheLastFrame) {
  UniverseStream stream(Config(LossAction::kSafeValue));
  ASSERT_TRUE(stream.Apply(kA, 100, 1, kFull).ok());
  ASSERT_NE(stream.Poll(kStart), nullptr);
  EXPECT_EQ(stream.Remove(kA), UniverseStream::Removal::kRemaining);
  const UniverseFrame* frame = stream.Poll(kStart + absl::Milliseconds(25));
  ASSERT_NE(frame, nullptr);
  EXPECT_THAT(frame->channels().first(2), ElementsAre(7, 0));
}

}  // namespace
}  // namespace wsc_server

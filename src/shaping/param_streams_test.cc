#include "src/shaping/param_streams.h"

#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc_server/value.h"
#include "src/shaping/source_id.h"

namespace wsc_server {
namespace {

// A setting that another thread changes between two reads.
struct GrowingInterval : Value<absl::Duration> {
  [[nodiscard]] absl::Duration Get() const override {
    return short_reads-- > 0 ? absl::Milliseconds(10) : absl::Seconds(1);
  }
  mutable int short_reads = 0;
};

TEST(ParamStreamsTest, KeepsAValueWhoseIntervalGrowsWhileItIsDue) {
  GrowingInterval interval;
  ParamStreams<int, int> params(interval, {});
  std::vector<int> sent;
  const auto poll = [&](absl::Time now) {
    return params.Poll(
        now, [](int /*key*/) { return absl::InfinitePast(); },
        [&](int /*key*/, int value) { sent.push_back(value); });
  };
  const absl::Time start = absl::UnixEpoch();
  ASSERT_TRUE(params.Update(SourceId{1}, 7, 1, nullptr).ok());
  poll(start);
  ASSERT_TRUE(params.Update(SourceId{1}, 7, 2, nullptr).ok());
  interval.short_reads = 2;  // due by the first two looks, not by the last
  EXPECT_EQ(poll(start + absl::Milliseconds(20)), start + absl::Seconds(1));
  EXPECT_THAT(sent, testing::ElementsAre(1));
  poll(start + absl::Seconds(1));
  EXPECT_THAT(sent, testing::ElementsAre(1, 2));
}

}  // namespace
}  // namespace wsc_server

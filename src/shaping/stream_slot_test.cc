#include "src/shaping/stream_slot.h"

#include "absl/time/time.h"
#include "gtest/gtest.h"
#include "libwsc_server/value.h"
#include "src/metrics/metrics.h"
#include "src/shaping/policy.h"

namespace wsc_server {
namespace {

const RateLimits kLimits = {.min_send_interval = absl::Milliseconds(25),
                            .keepalive_interval = absl::Seconds(1)};
const absl::Time kStart = absl::UnixEpoch();

int Sent(StreamSlot<int>& slot, absl::Time now) {
  const int* value = slot.Poll(now);
  return value != nullptr ? *value : -1;  // -1: nothing sent
}

struct Setting : Value<absl::Duration> {
  explicit Setting(absl::Duration initial) : value(initial) {}
  [[nodiscard]] absl::Duration Get() const override { return value; }
  absl::Duration value;
};

TEST(StreamSlotTest, FollowsItsRatesWhileItRuns) {
  Setting shortest(absl::Milliseconds(25));
  Setting longest(absl::Seconds(1));
  StreamSlot<int> slot(
      {.min_send_interval = shortest, .keepalive_interval = longest});
  slot.Update(1);
  ASSERT_EQ(Sent(slot, kStart), 1);
  longest.value = absl::Milliseconds(100);
  EXPECT_EQ(slot.NextDeadline(), kStart + absl::Milliseconds(100));
  slot.Update(2);
  shortest.value = absl::Milliseconds(50);
  EXPECT_EQ(Sent(slot, kStart + absl::Milliseconds(49)), -1);
  EXPECT_EQ(Sent(slot, kStart + absl::Milliseconds(50)), 2);
}

TEST(StreamSlotTest, SendsNothingBeforeTheFirstUpdate) {
  StreamSlot<int> slot(kLimits);
  EXPECT_EQ(slot.NextDeadline(), absl::InfiniteFuture());
  EXPECT_EQ(Sent(slot, kStart + absl::Hours(1)), -1);
}

TEST(StreamSlotTest, SendsTheFirstUpdateAtOnce) {
  StreamSlot<int> slot(kLimits);
  slot.Update(1);
  EXPECT_EQ(Sent(slot, kStart), 1);
}

TEST(StreamSlotTest, CoalescesUpdatesWithinTheMinimumInterval) {
  StreamSlot<int> slot(kLimits);
  slot.Update(1);
  ASSERT_EQ(Sent(slot, kStart), 1);
  slot.Update(2);
  slot.Update(3);
  EXPECT_EQ(slot.NextDeadline(), kStart + absl::Milliseconds(25));
  EXPECT_EQ(Sent(slot, kStart + absl::Milliseconds(10)), -1);
  EXPECT_EQ(Sent(slot, kStart + absl::Milliseconds(25)), 3);  // 2 never sent
}

TEST(StreamSlotTest, FlushSendsAnUnsentValueBeforeTheMinimumInterval) {
  StreamSlot<int> slot(kLimits);
  EXPECT_EQ(slot.Flush(kStart), nullptr);
  slot.Update(1);
  ASSERT_EQ(Sent(slot, kStart), 1);
  EXPECT_EQ(slot.Flush(kStart), nullptr);  // sent already
  slot.Update(2);
  const absl::Time soon = kStart + absl::Milliseconds(1);
  const int* value = slot.Flush(soon);
  ASSERT_NE(value, nullptr);
  EXPECT_EQ(*value, 2);
  EXPECT_EQ(slot.last_sent(), soon);
  slot.Update(3);  // the interval counts from the flush
  EXPECT_EQ(slot.NextDeadline(), soon + absl::Milliseconds(25));
}

TEST(StreamSlotTest, RepeatsTheLastValueAtTheKeepaliveInterval) {
  StreamSlot<int> slot(kLimits);
  slot.Update(7);
  ASSERT_EQ(Sent(slot, kStart), 7);
  EXPECT_EQ(slot.NextDeadline(), kStart + absl::Seconds(1));
  EXPECT_EQ(Sent(slot, kStart + absl::Milliseconds(999)), -1);
  EXPECT_EQ(Sent(slot, kStart + absl::Seconds(1)), 7);
  EXPECT_EQ(Sent(slot, kStart + absl::Seconds(2)), 7);
}

TEST(StreamSlotTest, AFreshSendRestartsTheKeepaliveInterval) {
  StreamSlot<int> slot(kLimits);
  slot.Update(1);
  ASSERT_EQ(Sent(slot, kStart), 1);
  slot.Update(2);
  ASSERT_EQ(Sent(slot, kStart + absl::Milliseconds(500)), 2);
  EXPECT_EQ(slot.NextDeadline(), kStart + absl::Milliseconds(1500));
}

TEST(StreamSlotTest, NoKeepaliveWithAZeroInterval) {
  StreamSlot<int> slot({.min_send_interval = absl::Milliseconds(25),
                        .keepalive_interval = absl::ZeroDuration()});
  slot.Update(1);
  ASSERT_EQ(Sent(slot, kStart), 1);
  EXPECT_EQ(slot.NextDeadline(), absl::InfiniteFuture());
  EXPECT_EQ(Sent(slot, kStart + absl::Hours(1)), -1);
}

TEST(StreamSlotTest, CountsUpdatesSendsRepeatsAndCoalesced) {
  Metrics metrics;
  const StreamCounters counters = metrics.Stream({});
  StreamSlot<int> slot(kLimits, counters);
  slot.Update(1);
  EXPECT_EQ(Sent(slot, kStart), 1);
  slot.Update(2);  // overwritten by 3 before the next send
  slot.Update(3);
  EXPECT_EQ(Sent(slot, kStart + absl::Milliseconds(25)), 3);
  EXPECT_EQ(Sent(slot, kStart + absl::Seconds(2)), 3);  // keepalive
  EXPECT_EQ(counters.updates->value(), 3u);
  EXPECT_EQ(counters.sent->value(), 3u);
  EXPECT_EQ(counters.repeats->value(), 1u);
  EXPECT_EQ(counters.coalesced->value(), 1u);
}

}  // namespace
}  // namespace wsc_server

#include "src/shaping/command_queue.h"

#include <cstddef>
#include <utility>
#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "testing/fake_value.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::Pair;

const absl::Time kStart = absl::UnixEpoch();
constexpr char kDesk = 'a';
constexpr char kOther = 'b';

class CommandQueueTest : public testing::Test {
 protected:
  absl::Time Poll(absl::Time now) {
    return queue_.Poll(
        now, [this](char) { return ready_; },
        [this](char to, int command) { sent_.emplace_back(to, command); });
  }
  std::vector<std::pair<char, int>> TakeSent() {
    return std::exchange(sent_, {});
  }

  FakeValue<absl::Duration> interval_{absl::Milliseconds(4)};
  CommandQueue<char, int> queue_{interval_, 2};
  absl::Time ready_ = absl::InfinitePast();
  std::vector<std::pair<char, int>> sent_;
};

TEST_F(CommandQueueTest, DelaysTheCommandsOfEachDestinationInOrder) {
  for (int i = 1; i <= 3; ++i) ASSERT_TRUE(queue_.Push(kDesk, i).ok());
  ASSERT_TRUE(queue_.Push(kOther, 9).ok());
  EXPECT_EQ(Poll(kStart), kStart + absl::Milliseconds(4));
  EXPECT_THAT(TakeSent(), ElementsAre(Pair(kDesk, 1), Pair(kOther, 9)));
  EXPECT_EQ(Poll(kStart + absl::Milliseconds(3)),
            kStart + absl::Milliseconds(4));
  EXPECT_THAT(TakeSent(), IsEmpty());
  Poll(kStart + absl::Milliseconds(4));
  EXPECT_EQ(Poll(kStart + absl::Milliseconds(8)), absl::InfiniteFuture());
  EXPECT_THAT(TakeSent(), ElementsAre(Pair(kDesk, 2), Pair(kDesk, 3)));
  // Also one that comes when nothing waits any more.
  ASSERT_TRUE(queue_.Push(kDesk, 4).ok());
  EXPECT_EQ(Poll(kStart + absl::Milliseconds(9)),
            kStart + absl::Milliseconds(12));
}

TEST_F(CommandQueueTest, SendsAllAtOnceWithoutALimit) {
  for (int i = 1; i <= 3; ++i) ASSERT_TRUE(queue_.Push(kDesk, i).ok());
  Poll(kStart);
  interval_.value = absl::ZeroDuration();
  EXPECT_EQ(Poll(kStart), absl::InfiniteFuture());
  EXPECT_THAT(TakeSent(),
              ElementsAre(Pair(kDesk, 1), Pair(kDesk, 2), Pair(kDesk, 3)));
}

TEST_F(CommandQueueTest, WaitsForTheDestination) {
  ready_ = kStart + absl::Milliseconds(7);
  ASSERT_TRUE(queue_.Push(kDesk, 1).ok());
  EXPECT_EQ(Poll(kStart), ready_);
  EXPECT_THAT(TakeSent(), IsEmpty());
  Poll(ready_);
  EXPECT_THAT(TakeSent(), ElementsAre(Pair(kDesk, 1)));
}

TEST_F(CommandQueueTest, RefusesWhatIsTooMuch) {
  for (size_t i = 0; i < CommandQueue<char, int>::kMaxWaiting; ++i) {
    ASSERT_TRUE(queue_.Push(kDesk, 1).ok());
  }
  EXPECT_FALSE(queue_.Push(kDesk, 2).ok());
  EXPECT_TRUE(queue_.Push(kOther, 1).ok());
  EXPECT_FALSE(queue_.Push('c', 1).ok());  // a third destination
  Poll(kStart);
  Poll(kStart + absl::Milliseconds(4));  // forgets the one that is done
  EXPECT_TRUE(queue_.Push('c', 1).ok());
}

}  // namespace
}  // namespace wsc_server

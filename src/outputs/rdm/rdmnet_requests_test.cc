#include "src/outputs/rdm/rdmnet_requests.h"

#include <cstdint>
#include <utility>
#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::Pair;
using Outcome = RdmResult::Outcome;

class RdmnetRequestsTest : public ::testing::Test {
 protected:
  bool Add(uint32_t id, SourceId source = SourceId{1}) {
    return requests_.Add(id, source, now_, [this, id](const RdmResult& r) {
      results_.emplace_back(id, r.outcome);
      data_size_ = r.data.size();
    });
  }
  static rdmnet::Answer AnswerTo(uint32_t id, std::vector<uint8_t> data,
                                 bool nack = false) {
    return {.sequence = id, .nack = nack, .data = std::move(data)};
  }

  absl::Time now_ = absl::FromUnixSeconds(1000);
  std::vector<std::pair<uint32_t, Outcome>> results_;
  size_t data_size_ = 0;
  RdmnetRequests requests_;
};

TEST_F(RdmnetRequestsTest, EachEndsOnce) {
  for (const uint32_t id : {1u, 2u, 3u, 4u}) EXPECT_TRUE(Add(id));
  EXPECT_TRUE(requests_.OnAnswer(AnswerTo(2, {1})));
  EXPECT_FALSE(requests_.OnAnswer(AnswerTo(2, {1})));
  EXPECT_TRUE(requests_.OnAnswer(AnswerTo(1, {0, 6}, /*nack=*/true)));
  requests_.OnNoAnswer(3);
  now_ += RdmnetRequests::kGiveUp;
  EXPECT_EQ(requests_.Tick(now_), absl::InfiniteFuture());
  EXPECT_THAT(
      results_,
      ElementsAre(Pair(2, Outcome::kAck), Pair(1, Outcome::kNack),
                  Pair(3, Outcome::kNoAnswer), Pair(4, Outcome::kBusy)));
}

TEST_F(RdmnetRequestsTest, ForgetsThoseOfASessionThatCloses) {
  Add(1);
  Add(2, SourceId{2});
  requests_.Remove(SourceId{1});
  requests_.FailAll();
  EXPECT_THAT(results_, ElementsAre(Pair(2, Outcome::kNoAnswer)));
}

TEST_F(RdmnetRequestsTest, LimitsWhatWaitsAndWhatComesBack) {
  for (uint32_t id = 1; id <= RdmnetRequests::kMaxWaiting; ++id) Add(id);
  EXPECT_THAT(results_, IsEmpty());
  EXPECT_FALSE(Add(5000));
  EXPECT_THAT(results_, ElementsAre(Pair(5000, Outcome::kBusy)));
  requests_.OnAnswer(AnswerTo(1, std::vector<uint8_t>(kMaxRdmAnswer + 1)));
  EXPECT_EQ(results_.back(), std::pair(1u, Outcome::kTruncated));
  EXPECT_EQ(data_size_, kMaxRdmAnswer);
}

}  // namespace
}  // namespace wsc_server

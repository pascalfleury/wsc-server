#include "src/outputs/rdm/rdm_transactions.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/artnet/artnet.h"
#include "src/metrics/metrics.h"
#include "src/rdm/rdm.h"
#include "testing/fake_datagram_sender.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;
using Outcome = RdmResult::Outcome;
using Type = rdm::ResponseType;

constexpr rdm::Uid kServer = {.manufacturer = 0x7FF0, .device = 1};
constexpr RdmPort kPort = {.ip = {10, 0, 0, 5}, .port_address = 0x0103};
constexpr uint16_t kPid = 0x0060;

rdm::Uid Device(uint32_t id) { return {.manufacturer = 0x6574, .device = id}; }

RdmQuery Get(uint32_t device = 1) {
  return {.kind = RdmQuery::Kind::kGet,
          .uid = Device(device),
          .pid = kPid,
          .data = {}};
}
RdmQuery Set(uint32_t device = 1) {
  RdmQuery query = Get(device);
  query.kind = RdmQuery::Kind::kSet;
  query.data = {0, 5};
  return query;
}

// A request as the server sent it.
struct Sent {
  rdm::Uid device;
  uint8_t transaction;
  bool set;
  uint16_t pid;
  std::vector<uint8_t> data;
};

class RdmTransactionsTest : public ::testing::Test {
 protected:
  void Add(RdmQuery query, SourceId source = SourceId{1}) {
    transactions_.Add(kPort, std::move(query), source, [this](RdmResult r) {
      results_.push_back(std::move(r));
    });
    next_ = transactions_.Tick(now_);
  }

  void Advance(absl::Duration by) {
    now_ += by;
    next_ = transactions_.Tick(now_);
  }

  // The last request, read from its bytes (E1.20, after the 24 of ArtRdm).
  Sent Last() {
    EXPECT_FALSE(sender_.sent.empty());
    if (sender_.sent.empty()) return {};
    const std::vector<uint8_t>& p = sender_.sent.back().bytes;
    EXPECT_EQ(p[9], 0x83);
    EXPECT_EQ(p[21], 0x01);
    EXPECT_EQ(p[23], 0x03);
    const std::span m = std::span(p).subspan(artnet::kRdmHeaderSize);
    return {.device = rdm::UidFromBytes({m[2], m[3], m[4], m[5], m[6], m[7]}),
            .transaction = m[14],
            .set = m[19] == 0x30,
            .pid = static_cast<uint16_t>((m[20] << 8) | m[21]),
            .data = {m.begin() + 23, m.begin() + 23 + m[22]}};
  }

  // A device's answer to `request`, with changes by `change`.
  template <typename F>
  void Answer(const Sent& request, Type type, const std::vector<uint8_t>& data,
              F change, const RdmPort& port = kPort) {
    rdm::Request r = {.source = request.device,
                      .destination = kServer,
                      .transaction = request.transaction,
                      .set = request.set,
                      .pid = request.pid,
                      .data = data};
    change(r);
    std::vector<uint8_t> m = rdm::Encode(r).value();
    m[15] = static_cast<uint8_t>(type);
    ++m[19];  // the command class of the response
    unsigned sum = 0xCC;
    for (size_t i = 0; i + 2 < m.size(); ++i) sum += m[i];
    m[m.size() - 2] = static_cast<uint8_t>(sum >> 8);
    m[m.size() - 1] = static_cast<uint8_t>(sum & 0xFF);
    transactions_.OnRdm(port, m, now_);
    next_ = transactions_.Tick(now_);
  }
  void Answer(Type type, const std::vector<uint8_t>& data) {
    Answer(Last(), type, data, [](rdm::Request&) {});
  }
  // An answer from the device's queue to a poll.
  void AnswerQueued(Type type, bool set, uint16_t pid,
                    const std::vector<uint8_t>& data) {
    Answer(Last(), type, data, [set, pid](rdm::Request& r) {
      r.set = set;
      r.pid = pid;
    });
  }

  Metrics metrics_;
  FakeDatagramSender sender_;
  RdmTransactions transactions_{kServer, sender_, metrics_};
  absl::Time now_ = absl::UnixEpoch();
  absl::Time next_;
  std::vector<RdmResult> results_;
};

TEST_F(RdmTransactionsTest, SendsAGetAndReturnsItsAnswer) {
  Add(Get());
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_EQ(sender_.sent[0].to,
            (Ipv4Endpoint{.address = kPort.ip, .port = artnet::kPort}));
  const Sent request = Last();
  EXPECT_EQ(request.device, Device(1));
  EXPECT_FALSE(request.set);
  EXPECT_EQ(request.pid, kPid);
  EXPECT_EQ(next_, now_ + RdmTransactions::kResponseTimeout);

  Answer(Type::kAck, {1, 2, 3});
  ASSERT_EQ(results_.size(), 1u);
  EXPECT_EQ(results_[0].outcome, Outcome::kAck);
  EXPECT_THAT(results_[0].data, ElementsAre(1, 2, 3));
  EXPECT_EQ(next_, absl::InfiniteFuture());

  Add(Set());
  EXPECT_TRUE(Last().set);
  EXPECT_THAT(Last().data, ElementsAre(0, 5));
  Answer(Type::kNack, {0, 6});
  ASSERT_EQ(results_.size(), 2u);
  EXPECT_EQ(results_[1].outcome, Outcome::kNack);
  EXPECT_THAT(results_[1].data, ElementsAre(0, 6));
}

TEST_F(RdmTransactionsTest, TriesThreeTimesAndTakesALateAnswer) {
  Add(Get());
  const Sent first = Last();
  Advance(absl::Milliseconds(999));
  EXPECT_EQ(sender_.sent.size(), 1u);
  Advance(absl::Milliseconds(1));
  ASSERT_EQ(sender_.sent.size(), 2u);
  EXPECT_NE(Last().transaction, first.transaction);
  Answer(first, Type::kAck, {1}, [](rdm::Request&) {});
  ASSERT_EQ(results_.size(), 1u);
  EXPECT_EQ(results_[0].outcome, Outcome::kAck);

  Add(Get());
  for (int i = 0; i < 5; ++i) Advance(RdmTransactions::kResponseTimeout);
  EXPECT_EQ(sender_.sent.size(), 5u);
  ASSERT_EQ(results_.size(), 2u);
  EXPECT_EQ(results_[1].outcome, Outcome::kNoAnswer);
}

TEST_F(RdmTransactionsTest, IgnoresAnswersThatAreNotForIt) {
  Add(Get());
  const Sent request = Last();
  const auto none = [](rdm::Request&) {};
  Answer(request, Type::kAck, {}, [](auto& r) { r.source = Device(2); });
  Answer(request, Type::kAck, {}, [](auto& r) { r.destination.device = 9; });
  Answer(request, Type::kAck, {}, [](auto& r) { ++r.transaction; });
  Answer(request, Type::kAck, {}, [](auto& r) { r.pid = 0x50; });
  Answer(request, Type::kAck, {}, [](auto& r) { r.set = true; });
  Answer(request, Type::kAck, {}, [](auto& r) { r.sub_device = 1; });
  Answer(request, Type::kAck, {}, none,
         {.ip = {10, 0, 0, 9}, .port_address = kPort.port_address});
  transactions_.OnRdm(kPort, std::vector<uint8_t>(30), now_);
  EXPECT_THAT(results_, IsEmpty());
  Answer(request, Type::kAck, {}, none);
  EXPECT_EQ(results_.size(), 1u);
  Answer(request, Type::kAck, {}, none);  // twice
  EXPECT_EQ(results_.size(), 1u);
}

TEST_F(RdmTransactionsTest, SendsOneRequestAtATimeOnAPort) {
  Add(Get(1));
  Add(Get(2));
  EXPECT_EQ(sender_.sent.size(), 1u);
  Answer(Type::kAck, {});
  ASSERT_EQ(sender_.sent.size(), 2u);
  EXPECT_EQ(Last().device, Device(2));

  // Another port does not wait.
  transactions_.Add({.ip = kPort.ip, .port_address = 4}, Get(3), SourceId{1},
                    [](const RdmResult&) {});
  transactions_.Tick(now_);
  EXPECT_EQ(sender_.sent.size(), 3u);
}

TEST_F(RdmTransactionsTest, FetchesTheAnswerOfADeviceThatNeedsTime) {
  Add(Get(1));
  Add(Set(1));  // waits for the first: the order counts for one device
  Add(Get(2));
  Answer(Type::kAckTimer, {0, 15});  // 1.5 s
  // Meanwhile the port serves the other device.
  EXPECT_EQ(Last().device, Device(2));
  Answer(Type::kAck, {2});
  ASSERT_EQ(results_.size(), 1u);
  EXPECT_EQ(sender_.sent.size(), 2u);
  EXPECT_EQ(next_, now_ + absl::Milliseconds(1500));

  Advance(absl::Milliseconds(1500));
  EXPECT_EQ(Last().device, Device(1));
  EXPECT_EQ(Last().pid, rdm::kPidQueuedMessage);
  EXPECT_THAT(Last().data, ElementsAre(0x04));
  // First something else, then the answer.
  AnswerQueued(Type::kAck, false, 0x00F0, {0, 1});
  EXPECT_EQ(Last().pid, rdm::kPidQueuedMessage);
  EXPECT_EQ(results_.size(), 1u);
  AnswerQueued(Type::kAck, false, kPid, {7});
  ASSERT_EQ(results_.size(), 2u);
  EXPECT_EQ(results_[1].outcome, Outcome::kAck);
  EXPECT_THAT(results_[1].data, ElementsAre(7));
  EXPECT_TRUE(Last().set);
}

TEST_F(RdmTransactionsTest, AsksAgainWhenTheDeviceQueuedNothing) {
  Add(Get());
  Answer(Type::kAckTimer, {0, 1});
  Advance(absl::Milliseconds(100));
  AnswerQueued(Type::kAck, false, rdm::kPidStatusMessages, {});
  EXPECT_EQ(Last().pid, kPid);
  Answer(Type::kAckTimer, {0, 1});
  Advance(absl::Milliseconds(100));
  AnswerQueued(Type::kNack, false, rdm::kPidQueuedMessage, {0, 0});
  EXPECT_EQ(Last().pid, kPid);
  Answer(Type::kAck, {9});
  ASSERT_EQ(results_.size(), 1u);
  EXPECT_EQ(results_[0].outcome, Outcome::kAck);
}

// A SET is not sent again: it may do something twice.
TEST_F(RdmTransactionsTest, NeverRepeatsASetTheDeviceAccepted) {
  Add(Set());
  Answer(Type::kAckTimer, {0, 1});
  Advance(absl::Milliseconds(100));
  for (int i = 0; i < 40 && results_.empty(); ++i) {
    EXPECT_EQ(Last().pid, rdm::kPidQueuedMessage);
    AnswerQueued(Type::kAck, false, rdm::kPidStatusMessages, {});
    Advance(RdmTransactions::kPollInterval);
  }
  ASSERT_EQ(results_.size(), 1u);
  EXPECT_EQ(results_[0].outcome, Outcome::kBusy);

  Add(Set());
  Answer(Type::kAckTimer, {0, 1});
  Advance(absl::Milliseconds(100));
  AnswerQueued(Type::kNack, false, rdm::kPidQueuedMessage, {0, 0});
  ASSERT_EQ(results_.size(), 2u);
  EXPECT_EQ(results_[1].outcome, Outcome::kBusy);
}

TEST_F(RdmTransactionsTest, GivesUpOnADeviceThatNeverFinishes) {
  Add(Get());
  Answer(Type::kAckTimer, {0xFF, 0xFF});  // nearly two hours
  EXPECT_EQ(next_, now_ + RdmTransactions::kGiveUp);
  Advance(RdmTransactions::kGiveUp);
  ASSERT_EQ(results_.size(), 1u);
  EXPECT_EQ(results_[0].outcome, Outcome::kBusy);
}

TEST_F(RdmTransactionsTest, PutsAnAnswerInPartsTogether) {
  Add(Get());
  Answer(Type::kAckOverflow, {1, 2});
  EXPECT_EQ(sender_.sent.size(), 2u);
  EXPECT_EQ(Last().pid, kPid);
  Answer(Type::kAckOverflow, {3});
  Answer(Type::kAck, {4});
  ASSERT_EQ(results_.size(), 1u);
  EXPECT_EQ(results_[0].outcome, Outcome::kAck);
  EXPECT_THAT(results_[0].data, ElementsAre(1, 2, 3, 4));

  Add(Get());
  for (int i = 0; i < 300 && results_.size() == 1; ++i) {
    Answer(Type::kAckOverflow, std::vector<uint8_t>(231));
  }
  ASSERT_EQ(results_.size(), 2u);
  EXPECT_EQ(results_[1].outcome, Outcome::kTruncated);
  EXPECT_EQ(results_[1].data.size(), RdmTransactions::kMaxAnswer);

  // Parts without data never end by their size.
  Add(Get());
  for (int i = 0; i < 100 && results_.size() == 2; ++i) {
    Answer(Type::kAckOverflow, {});
    Advance(absl::Milliseconds(500));
  }
  ASSERT_EQ(results_.size(), 3u);
}

TEST_F(RdmTransactionsTest, IsBusyWhenTooManyWait) {
  for (size_t i = 0; i < RdmTransactions::kMaxQueued; ++i) Add(Get());
  EXPECT_THAT(results_, IsEmpty());
  Add(Get());
  ASSERT_EQ(results_.size(), 1u);
  EXPECT_EQ(results_[0].outcome, Outcome::kBusy);
}

TEST_F(RdmTransactionsTest, DropsTheRequestsOfASourceThatIsGone) {
  Add(Get(1), SourceId{1});
  const Sent dropped = Last();
  Add(Get(2), SourceId{1});
  Add(Get(3), SourceId{2});
  transactions_.Remove(SourceId{1});
  Advance(absl::ZeroDuration());
  EXPECT_EQ(Last().device, Device(3));
  Answer(dropped, Type::kAck, {}, [](rdm::Request&) {});
  EXPECT_THAT(results_, IsEmpty());
  Answer(Type::kAck, {});
  EXPECT_EQ(results_.size(), 1u);
}

}  // namespace
}  // namespace wsc_server

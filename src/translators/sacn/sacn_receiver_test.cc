#include "src/translators/sacn/sacn_receiver.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::UnorderedElementsAre;

// Records what the receiver hands on, as text: "u1 p100 [1 2]", "lost u1",
// "sync 5".
class RecordingSink final : public SacnUniverseSink {
 public:
  void OnUniverse(uint16_t universe, uint8_t priority,
                  std::span<const uint8_t> slots) override {
    std::string text = absl::StrCat("u", universe, " p", priority, " [");
    for (size_t i = 0; i < slots.size(); ++i) {
      absl::StrAppend(&text, i == 0 ? "" : " ", slots[i]);
    }
    events.push_back(text + "]");
  }
  void OnUniverseLost(uint16_t universe) override {
    events.push_back(absl::StrCat("lost u", universe));
  }
  void OnSyncAddress(uint16_t sync_address) override {
    events.push_back(absl::StrCat("sync ", sync_address));
  }

  std::vector<std::string> events;
};

const Uuid kConsole =
    Uuid::Parse("11111111-2222-4333-8444-555555555555").value();
const Uuid kBackup =
    Uuid::Parse("66666666-7777-4888-9999-aaaaaaaaaaaa").value();
const Uuid kOwn = Uuid::Parse("35797cde-3def-48f8-bb5a-19713477591e").value();
const absl::Time kStart = absl::UnixEpoch();
constexpr std::array<uint16_t, 2> kUniverses = {1, 2};

struct Data {
  Uuid cid = kConsole;
  uint16_t universe = 1;
  uint8_t priority = 100;
  uint8_t sequence = 0;
  uint8_t options = 0;
  uint16_t sync_address = 0;
  std::vector<uint8_t> slots = {1, 2};
};

class SacnReceiverTest : public testing::Test {
 protected:
  void Receive(const Data& d, absl::Time at = kStart) {
    std::array<uint8_t, e131::kMaxPacketSize> out{};
    const size_t size = e131::Encode({.cid = d.cid,
                                      .source_name = "console",
                                      .priority = d.priority,
                                      .sync_address = d.sync_address,
                                      .sequence = d.sequence,
                                      .options = d.options,
                                      .universe = d.universe,
                                      .slots = d.slots},
                                     out)
                            .value();
    receiver_.OnDatagram(std::span(out).first(size), at);
  }
  void Sync(uint16_t address, absl::Time at, uint8_t sequence = 0) {
    std::array<uint8_t, e131::kSyncPacketSize> out{};
    ASSERT_TRUE(
        e131::EncodeSync(
            {.cid = kConsole, .sequence = sequence, .sync_address = address},
            out)
            .ok());
    receiver_.OnDatagram(out, at);
  }

  RecordingSink sink_;
  SacnReceiver receiver_{kUniverses, {kOwn}, 2, sink_};
};

TEST_F(SacnReceiverTest, HandsOnAUniverseWithItsPriority) {
  Receive({.priority = 120, .slots = {9, 0, 7}});
  EXPECT_THAT(sink_.events, ElementsAre("u1 p120 [9 0 7]"));
}

TEST_F(SacnReceiverTest, IgnoresOtherUniversesOwnPacketsPreviewAndGarbage) {
  Receive({.universe = 3});
  Receive({.cid = kOwn});
  Receive({.options = e131::kOptionPreview});
  constexpr std::array<uint8_t, 4> kGarbage = {1, 2, 3, 4};
  receiver_.OnDatagram(kGarbage, kStart);
  EXPECT_THAT(sink_.events, IsEmpty());
}

TEST_F(SacnReceiverTest, HighestPriorityWinsAndEqualPrioritiesMergeHtp) {
  Receive({.cid = kConsole, .priority = 100, .slots = {10, 200}});
  Receive({.cid = kBackup, .priority = 100, .slots = {50, 20}});
  Receive({.cid = kBackup, .priority = 150, .sequence = 1, .slots = {5, 5}});
  EXPECT_THAT(sink_.events, ElementsAre("u1 p100 [10 200]", "u1 p100 [50 200]",
                                        "u1 p150 [5 5]"));
}

TEST_F(SacnReceiverTest, DropsPacketsFromSourcesOverTheLimit) {
  Receive({.cid = kConsole, .slots = {10}});
  Receive({.cid = kBackup, .slots = {20}});
  sink_.events.clear();
  Receive({.cid = Uuid::FromBytes({3}), .slots = {30}});
  EXPECT_THAT(sink_.events, IsEmpty());
}

TEST_F(SacnReceiverTest, DropsOutOfOrderPackets) {
  Receive({.sequence = 10, .slots = {1}});
  Receive({.sequence = 9, .slots = {2}});    // one behind
  Receive({.sequence = 10, .slots = {3}});   // repeated
  Receive({.sequence = 250, .slots = {4}});  // 16 behind
  Receive({.sequence = 11, .slots = {5}});
  Receive({.sequence = 240, .slots = {6}});  // 27 behind: a restart, taken
  EXPECT_THAT(sink_.events,
              ElementsAre("u1 p100 [1]", "u1 p100 [5]", "u1 p100 [6]"));
}

TEST_F(SacnReceiverTest, ChannelsThatASourceNoLongerSendsGoToZero) {
  Receive({.sequence = 0, .slots = {1, 2, 255, 255}});
  Receive({.sequence = 1, .slots = {3, 4}});
  Receive({.sequence = 2, .slots = {5}});
  Receive({.sequence = 3, .slots = {6, 7, 8}});
  EXPECT_THAT(sink_.events,
              ElementsAre("u1 p100 [1 2 255 255]", "u1 p100 [3 4 0 0]",
                          "u1 p100 [5 0 0 0]", "u1 p100 [6 7 8 0]"));
}

TEST_F(SacnReceiverTest, LosesASourceAfterTwoAndAHalfSeconds) {
  Receive({.cid = kConsole, .slots = {200}});
  Receive({.cid = kBackup, .slots = {10}}, kStart + absl::Seconds(1));
  EXPECT_EQ(receiver_.Tick(kStart + absl::Seconds(1)),
            kStart + absl::Milliseconds(2500) + absl::Nanoseconds(1));
  receiver_.Tick(kStart + absl::Milliseconds(2500));
  EXPECT_EQ(sink_.events.size(), 2u);  // not yet: "longer than" 2.5 s

  receiver_.Tick(kStart + absl::Milliseconds(2501));
  receiver_.Tick(kStart + absl::Milliseconds(3501));
  EXPECT_THAT(sink_.events, ElementsAre("u1 p100 [200]", "u1 p100 [200]",
                                        "u1 p100 [10]", "lost u1"));
  EXPECT_EQ(receiver_.Tick(kStart + absl::Seconds(10)), absl::InfiniteFuture());
}

TEST_F(SacnReceiverTest, TerminatedStreamLeavesAtOnceAndItsDataIsIgnored) {
  Receive({.cid = kConsole, .slots = {200}});
  Receive({.cid = kBackup, .slots = {10}});
  Receive({.cid = kConsole,
           .sequence = 1,
           .options = e131::kOptionStreamTerminated,
           .slots = {255}});
  Receive({.cid = kBackup,
           .sequence = 1,
           .options = e131::kOptionStreamTerminated});
  EXPECT_THAT(sink_.events, ElementsAre("u1 p100 [200]", "u1 p100 [200]",
                                        "u1 p100 [10]", "lost u1"));
}

TEST_F(SacnReceiverTest, SynchronisedDataWaitsForItsSyncPacket) {
  // No sync packet seen yet: processed at once (E1.31 section 6.2.4.1).
  Receive({.sequence = 0, .sync_address = 5, .slots = {1}});
  Sync(5, kStart);
  Receive({.universe = 1, .sequence = 1, .sync_address = 5, .slots = {2}});
  Receive({.universe = 2, .sequence = 0, .sync_address = 5, .slots = {3}});
  EXPECT_THAT(sink_.events, ElementsAre("sync 5", "u1 p100 [1]"));

  sink_.events.clear();
  Sync(5, kStart + absl::Milliseconds(20), 1);
  EXPECT_THAT(sink_.events, UnorderedElementsAre("u1 p100 [2]", "u2 p100 [3]"));
}

// A sync packet can arrive by unicast or for another receiver on this
// machine, before the data that names its address.
TEST_F(SacnReceiverTest, JoinsASyncGroupThatWasHeardBeforeItsData) {
  Sync(5, kStart);
  Receive({.sync_address = 5, .slots = {1}});
  EXPECT_THAT(sink_.events, ElementsAre("sync 5", "u1 p100 [1]"));
}

TEST_F(SacnReceiverTest, HeldDataIsReleasedWhenSyncStops) {
  Receive({.sync_address = 5, .slots = {9}});
  Sync(5, kStart);
  sink_.events.clear();
  Receive({.sequence = 1, .sync_address = 5, .slots = {1}},
          kStart + absl::Seconds(1));
  EXPECT_THAT(sink_.events, IsEmpty());
  receiver_.Tick(kStart + absl::Milliseconds(2501));
  EXPECT_THAT(sink_.events, ElementsAre("u1 p100 [1]"));
}

TEST_F(SacnReceiverTest, ForcedSyncKeepsHoldingWhenSyncStops) {
  Receive({.sync_address = 5, .slots = {9}});
  Sync(5, kStart);
  sink_.events.clear();
  Receive({.sequence = 1,
           .options = e131::kOptionForceSync,
           .sync_address = 5,
           .slots = {1}},
          kStart + absl::Seconds(1));
  receiver_.Tick(kStart + absl::Seconds(2));
  receiver_.Tick(kStart + absl::Seconds(3));
  EXPECT_THAT(sink_.events, IsEmpty());
  Sync(5, kStart + absl::Seconds(3), 1);
  EXPECT_THAT(sink_.events, ElementsAre("u1 p100 [1]"));
}

// The input's socket gets them too when the host has joined their group.
TEST_F(SacnReceiverTest, IgnoresUniverseDiscovery) {
  std::array<uint8_t, e131::kMaxDiscoveryPacketSize> out{};
  const size_t size =
      e131::EncodeDiscovery(
          {.cid = kConsole, .source_name = "console", .universes = {1}}, out)
          .value();
  receiver_.OnDatagram(std::span(out).first(size), kStart);
  EXPECT_THAT(sink_.events, IsEmpty());
}

}  // namespace
}  // namespace wsc_server

#include "src/feedback/feedback_router.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/packet_handler.h"
#include "libwsc_server/testing/fake_clock.h"
#include "libwsc_server/testing/fake_packet_handler.h"
#include "src/common/address_pattern.h"
#include "src/feedback/feedback.h"
#include "src/feedback/feedback_session.h"
#include "src/metrics/metrics.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::SizeIs;

class FakeSession final : public FeedbackSink {
 public:
  [[nodiscard]] bool ReadyForFeedback() const override { return ready; }
  void SendFeedback(std::shared_ptr<const std::string> json) override {
    sent.push_back(*json);
  }
  std::vector<std::string> Take() { return std::exchange(sent, {}); }

  bool ready = true;
  std::vector<std::string> sent;
};

Feedback Fader(int value, const std::string& address = "audio.track.3.level") {
  return {
      .message = {{"source", "midi"}, {"address", address}, {"value", value}},
      .address = address};
}
std::string FaderText(int value) {
  return absl::StrCat(
      R"({"address":"audio.track.3.level","source":"midi","value":)", value,
      "}");
}
Feedback Note(int number) {
  return {.message = {{"number", number}}, .address = {}, .event = true};
}

class FeedbackRouterTest : public testing::Test {
 protected:
  void Publish(FeedbackRouter& router, Feedback feedback) {
    router.Publish(std::move(feedback));
    Poll();
  }
  void Poll() {
    io_.restart();
    io_.poll();
  }

  asio::io_context io_;
  FakeClock clock_;
  Metrics metrics_;
  std::shared_ptr<FakeSession> a_ = std::make_shared<FakeSession>();
  std::shared_ptr<FakeSession> b_ = std::make_shared<FakeSession>();
};

TEST_F(FeedbackRouterTest, SendsToEverySessionUntilItEnds) {
  FeedbackRouter router(io_.get_executor(), clock_, {}, {}, metrics_);
  PacketHandlerLog log;
  {
    FeedbackSession a(std::make_unique<FakePacketHandler>(log), router,
                      "10.0.0.1:5000");
    FeedbackSession b(std::make_unique<FakePacketHandler>(log), router, "");
    a.OnStart(a_);
    b.OnStart(b_);
    Publish(router, Fader(1));
    EXPECT_THAT(a_->Take(), ElementsAre(FaderText(1)));
    EXPECT_THAT(b_->Take(), ElementsAre(FaderText(1)));
    EXPECT_TRUE(a.OnPacket({}).ok());
    EXPECT_THAT(log.packets, SizeIs(1));
  }
  clock_.Advance(absl::Seconds(1));
  Publish(router, Fader(2));
  EXPECT_THAT(a_->sent, IsEmpty());
}

TEST_F(FeedbackRouterTest, MergesValuesButNeverEvents) {
  FeedbackRouter router(io_.get_executor(), clock_, {}, {}, metrics_);
  router.Connect(a_, "");
  for (int i = 1; i <= 3; ++i) Publish(router, Fader(i));
  for (int i = 1; i <= 3; ++i) Publish(router, Note(60));
  Publish(router, Fader(9, "audio.track.4.level"));  // a stream of its own
  EXPECT_THAT(a_->Take(), SizeIs(1 + 3 + 1));
  clock_.Advance(FeedbackRouter::kMinSendInterval);
  Publish(router, Note(61));
  EXPECT_THAT(a_->Take(), ElementsAre(R"({"number":61})", FaderText(3)));
}

// A tablet on a bad network: nothing piles up, yet it ends with the fader
// where it is, and with every note.
TEST_F(FeedbackRouterTest, ASlowClientGetsTheLatestValueLater) {
  FeedbackRouter router(io_.get_executor(), clock_, {}, {}, metrics_);
  router.Connect(a_, "");
  router.Connect(b_, "");
  a_->ready = false;
  for (int i = 1; i <= 50; ++i) {
    Publish(router, Fader(i));
    clock_.Advance(FeedbackRouter::kMinSendInterval);
  }
  Publish(router, Note(60));
  EXPECT_THAT(a_->sent, IsEmpty());
  EXPECT_THAT(b_->sent, SizeIs(51));
  a_->ready = true;
  Publish(router, Note(61));
  EXPECT_THAT(a_->Take(), ElementsAre(R"({"number":60})", R"({"number":61})",
                                      FaderText(50)));
}

TEST_F(FeedbackRouterTest, BoundsWhatWaitsForASlowClient) {
  FeedbackRouter router(io_.get_executor(), clock_, {}, {.events = 7},
                        metrics_);
  router.Connect(a_, "");
  a_->ready = false;
  for (int i = 0; i < 7 + 5; ++i) {
    router.Publish(Note(1));
  }
  Poll();
  a_->ready = true;
  Publish(router, Fader(1));
  EXPECT_THAT(a_->sent, SizeIs(7 + 1));
  EXPECT_EQ(metrics_.At({"feedback", "dropped"}).value(), 5u);
}

TEST_F(FeedbackRouterTest, BoundsTheParametersOfAClient) {
  FeedbackRouter router(io_.get_executor(), clock_, {}, {.params = 2},
                        metrics_);
  router.Connect(b_, "");
  Poll();
  for (int i = 0; i < 3; ++i) {
    router.Publish(Fader(i, absl::StrCat("audio.track.", i, ".level")));
  }
  Poll();
  EXPECT_THAT(b_->Take(), SizeIs(2));
  EXPECT_EQ(metrics_.At({"feedback", "dropped"}).value(), 1u);
}

// A flood of OSC from the network cannot queue without end in front of the
// router; what is queued is delivered, with one pass over the clients.
TEST_F(FeedbackRouterTest, BoundsWhatWaitsForTheRouter) {
  FeedbackRouter router(io_.get_executor(), clock_, {}, {.queued = 200},
                        metrics_);
  router.Connect(b_, "");
  Poll();
  for (int i = 0; i < 200 + 3; ++i) {
    router.Publish(Fader(i, absl::StrCat("audio.track.", i % 100, ".level")));
  }
  EXPECT_EQ(metrics_.At({"feedback", "dropped"}).value(), 3u);
  Poll();
  EXPECT_EQ(metrics_.At({"feedback", "received"}).value(), 200u);
  EXPECT_THAT(b_->Take(), SizeIs(100));  // the latest of each fader
  router.Publish(Fader(1));
  EXPECT_EQ(metrics_.At({"feedback", "dropped"}).value(), 3u);
}

TEST_F(FeedbackRouterTest, TheFirstMatchingRouteNamesTheSessions) {
  const auto pattern = [](const char* text) {
    return AddressPattern::Parse(text).value();
  };
  FeedbackRouter router(
      io_.get_executor(), clock_,
      {{.source = "midi",
        .address = pattern("audio.track.INDEX.level"),
        .sessions = {"10.0.0.2"}},
       {.source = std::nullopt,
        .address = pattern("audio.track.INDEX.mute"),
        .sessions = {}},
       {.source = "osc", .address = std::nullopt, .sessions = {"10.0.0.1"}}},
      {}, metrics_);
  router.Connect(a_, "10.0.0.1:5000");
  router.Connect(b_, "[::ffff:10.0.0.2]:5000");
  Publish(router, Fader(1));
  EXPECT_THAT(a_->Take(), IsEmpty());
  EXPECT_THAT(b_->Take(), SizeIs(1));
  Publish(router, Fader(1, "audio.track.3.mute"));
  EXPECT_THAT(a_->Take(), IsEmpty());
  EXPECT_THAT(b_->Take(), IsEmpty());
  Publish(router, {.message = {{"source", "osc"}}, .address = {}});
  EXPECT_THAT(a_->Take(), SizeIs(1));
  EXPECT_THAT(b_->Take(), IsEmpty());
  Publish(router, Note(1));  // no route: everyone
  EXPECT_THAT(a_->Take(), SizeIs(1));
  EXPECT_THAT(b_->Take(), SizeIs(1));
}

TEST_F(FeedbackRouterTest, ReplacesTextThatIsNotUtf8) {
  FeedbackRouter router(io_.get_executor(), clock_, {}, {}, metrics_);
  router.Connect(a_, "");
  Publish(router, {.message = {{"value", "\xFF"}}, .address = {}});
  EXPECT_THAT(a_->Take(), ElementsAre("{\"value\":\"\xEF\xBF\xBD\"}"));
}

TEST(HostAddressTest, WritesEachAddressInOneWay) {
  EXPECT_EQ(HostAddress("10.0.0.1"), "10.0.0.1");
  EXPECT_EQ(HostAddress("10.0.0.1:5000"), "10.0.0.1");
  EXPECT_EQ(HostAddress("::ffff:10.0.0.1"), "10.0.0.1");
  EXPECT_EQ(HostAddress("[::ffff:10.0.0.1]:5000"), "10.0.0.1");
  EXPECT_EQ(HostAddress("[fe80:0::1]:5000"), "fe80::1");
  EXPECT_EQ(HostAddress("fe80::1"), "fe80::1");
  EXPECT_EQ(HostAddress("[fe80:0::1%eth0]:5000"), "fe80::1%eth0");
  EXPECT_EQ(HostAddress("console.local"), std::nullopt);
  EXPECT_EQ(HostAddress("[::1"), std::nullopt);
  EXPECT_EQ(HostAddress(""), std::nullopt);
}

}  // namespace
}  // namespace wsc_server

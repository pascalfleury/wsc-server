// The next hop over loopback (DECISIONS.org D-46): a WscLink passes packets
// on to a WsServer and brings its replies back (CODING.org: real sockets
// only in tests/).

#include "src/outputs/wsc/wsc_link.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/testing/packets.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/packet_handler.h"
#include "src/metrics/metrics.h"
#include "src/routing/message.h"
#include "src/shaping/source_id.h"
#include "tests/ws_client.h"
#include "tests/ws_harness.h"

namespace wsc_server {
namespace {

using ::testing::AllOf;
using ::testing::ElementsAre;
using ::testing::Field;

// Records what the link reports, from its strand.
class WaitingSink final : public ReplySink {
 public:
  struct Result {
    uint32_t id;
    absl::Status status;
  };

  void OnResult(const wsc::Header& header,
                const absl::Status& status) override {
    absl::MutexLock lock(mutex_);
    results_.push_back({.id = header.id, .status = status});
  }
  void OnAnswer(const wsc::Header& header, QueryAnswer answer) override {
    absl::MutexLock lock(mutex_);
    answers_.emplace_back(header.id, answer.status);
  }

  // The first result, once it came; id 0 when none came.
  Result WaitResult() {
    absl::MutexLock lock(mutex_);
    const auto some = [this] { return !results_.empty(); };
    if (!mutex_.AwaitWithTimeout(absl::Condition(&some), kWait)) {
      return {.id = 0, .status = absl::DeadlineExceededError("no result")};
    }
    return results_.front();
  }
  // The first answer's id and status, once it came; id 0 when none came.
  std::pair<uint32_t, wsc::AnswerStatus> WaitAnswer() {
    absl::MutexLock lock(mutex_);
    const auto some = [this] { return !answers_.empty(); };
    if (!mutex_.AwaitWithTimeout(absl::Condition(&some), kWait)) {
      return {0, wsc::AnswerStatus::kSuccess};
    }
    return answers_.front();
  }

 private:
  absl::Mutex mutex_;
  std::vector<Result> results_ ABSL_GUARDED_BY(mutex_);
  std::vector<std::pair<uint32_t, wsc::AnswerStatus>> answers_
      ABSL_GUARDED_BY(mutex_);
};

// `bytes` as a routed message, from `source`, that passed through `via`.
Message Routed(const std::vector<uint8_t>& bytes, SourceId source,
               std::vector<std::string> via,
               const std::shared_ptr<ReplySink>& reply) {
  auto frame = std::make_shared<Frame>(bytes.size());
  std::ranges::copy(bytes, frame->mutable_buffer().begin());
  frame->set_size(bytes.size());
  wsc::Packet packet = wsc::Decode(frame->bytes()).value();
  return {
      .frame = std::move(frame),
      .packet = packet,
      .reply = reply,
      .source = source,
      .via = std::make_shared<const std::vector<std::string>>(std::move(via))};
}

class WscLinkTest : public testing::Test {
 public:
  WscLinkTest(const WscLinkTest&) = delete;
  WscLinkTest& operator=(const WscLinkTest&) = delete;

 protected:
  explicit WscLinkTest(const std::string& url = "", bool peer = false)
      : link_(io_.get_executor(), clock_,
              {.url = url.empty() ? next_.Url("") : url,
               .self = "B",
               .peer = peer},
              metrics_) {
    thread_ = std::thread([this] { io_.run(); });
  }
  ~WscLinkTest() override {
    work_.reset();
    io_.stop();
    thread_.join();
  }

  // Waits until the next hop's sACN output has `n` packets.
  bool WaitSubmitted(size_t n) {
    for (absl::Time end = absl::Now() + kWait; absl::Now() < end;) {
      if (next_.sacn().SubmittedCount() >= n) return true;
      absl::SleepFor(absl::Milliseconds(5));
    }
    return false;
  }

  Harness next_;
  SystemClock clock_;
  Metrics metrics_;
  asio::io_context io_;
  std::optional<asio::executor_work_guard<asio::io_context::executor_type>>
      work_{asio::make_work_guard(io_)};
  WscLink link_;
  std::thread thread_;
  std::shared_ptr<WaitingSink> sink_ = std::make_shared<WaitingSink>();
};

TEST_F(WscLinkTest, PassesPacketsOnAndBringsTheAckBack) {
  link_.Submit(Routed(Channels(42, wsc::Protocol::kSacn, wsc::flags::kAck),
                      SourceId{1}, {"A"}, sink_));
  const WaitingSink::Result result = sink_->WaitResult();
  EXPECT_EQ(result.id, 42u);  // the client's id, not the link's
  EXPECT_TRUE(result.status.ok()) << result.status;
  ASSERT_TRUE(WaitSubmitted(1));
  EXPECT_THAT(next_.origins(),
              ElementsAre(Field(&SessionOrigin::via, ElementsAre("A", "B"))));
}

class WscPeerLinkTest : public WscLinkTest {
 protected:
  WscPeerLinkTest() : WscLinkTest("", true) {}
};

TEST_F(WscPeerLinkTest, TellsThePeerToPassNothingOn) {
  link_.Submit(Routed(Channels(42, wsc::Protocol::kSacn, wsc::flags::kAck),
                      SourceId{1}, {"A"}, sink_));
  EXPECT_TRUE(sink_->WaitResult().status.ok());
  EXPECT_THAT(
      next_.origins(),
      ElementsAre(AllOf(Field(&SessionOrigin::via, ElementsAre("A", "B")),
                        Field(&SessionOrigin::from_peer, true))));
}

TEST_F(WscLinkTest, BringsTheNextHopsErrorBack) {
  next_.sacn().result =
      wsc::Error(wsc::ErrorCode::kConfigError, "no output here");
  link_.Submit(Routed(Channels(7), SourceId{1}, {}, sink_));
  const WaitingSink::Result result = sink_->WaitResult();
  EXPECT_EQ(result.id, 7u);
  EXPECT_EQ(wsc::GetErrorCode(result.status), wsc::ErrorCode::kConfigError);
  EXPECT_EQ(result.status.message(), "no output here");
}

TEST_F(WscLinkTest, BringsTheAnswerToAQueryBack) {
  static constexpr std::array<uint8_t, 6> kIpv4 = {10, 0, 0, 7, 0x15, 0xC0};
  const std::vector<uint8_t> query = EncodeOrDie(
      {.header = {.flags = wsc::flags::kTransport | wsc::flags::kGateway,
                  .id = 9},
       .transport = wsc::TransportDescriptor{.protocol = wsc::Protocol::kSacn,
                                             .iface = wsc::Iface::kUdp,
                                             .addr_type = wsc::AddrType::kIpv4,
                                             .addr_data = kIpv4,
                                             .params = {}},
       .body = wsc::StateQuery{
           .type = wsc::QueryType::kDiscover, .target_id = "", .extra = {}}});
  link_.Submit(Routed(query, SourceId{1}, {}, sink_));
  const auto [id, status] = sink_->WaitAnswer();
  EXPECT_EQ(id, 9u);
  // The fake sACN output takes no queries: the next hop's router says so.
  EXPECT_EQ(status, wsc::AnswerStatus::kNotSupported);
}

TEST_F(WscLinkTest, OneSessionPerSourceUntilTheSourceIsGone) {
  const auto other = std::make_shared<WaitingSink>();
  // One after the other: the next hop's fake output is not thread-safe.
  link_.Submit(Routed(Channels(1, wsc::Protocol::kSacn, wsc::flags::kAck),
                      SourceId{1}, {}, sink_));
  ASSERT_TRUE(sink_->WaitResult().status.ok());
  link_.Submit(Routed(Channels(1, wsc::Protocol::kSacn, wsc::flags::kAck),
                      SourceId{2}, {}, other));
  ASSERT_TRUE(other->WaitResult().status.ok());
  EXPECT_EQ(next_.origins().size(), 2u);
  ASSERT_TRUE(WaitSubmitted(2));
  const SourceId first = next_.sacn().submitted[0].source;
  const SourceId second = next_.sacn().submitted[1].source;
  EXPECT_NE(first, second);

  link_.RemoveSource(SourceId{1});
  bool removed = false;
  for (absl::Time end = absl::Now() + kWait; !removed && absl::Now() < end;) {
    removed = !next_.sacn().Removed().empty();
    absl::SleepFor(absl::Milliseconds(5));
  }
  ASSERT_TRUE(removed);
  // Source 1 sent first, so its session is the first at the next hop.
  EXPECT_THAT(next_.sacn().Removed(), ElementsAre(first));
}

// A next hop that takes the connection and then says nothing, like a
// server that lost power: no TCP close ever comes.
class SilentNextHop {
 public:
  SilentNextHop() {
    acceptor_.open(asio::ip::tcp::v4());
    acceptor_.bind({asio::ip::make_address_v4("127.0.0.1"), 0});
    acceptor_.listen();
    Accept();
    thread_ = std::thread([this] { io_.run(); });
  }
  ~SilentNextHop() {
    asio::post(io_, [this] { acceptor_.close(); });
    work_.reset();
    io_.stop();
    thread_.join();
  }
  SilentNextHop(const SilentNextHop&) = delete;
  SilentNextHop& operator=(const SilentNextHop&) = delete;

  [[nodiscard]] std::string Url() const {
    return absl::StrCat("ws://127.0.0.1:", acceptor_.local_endpoint().port());
  }
  [[nodiscard]] int accepted() const { return accepted_.load(); }
  // Closes what it accepted, as a next hop that stops.
  void CloseAll() {
    asio::post(io_, [this] { held_.clear(); });
  }

 private:
  void Accept() {
    acceptor_.async_accept(
        [this](const asio::error_code& ec, asio::ip::tcp::socket socket) {
          if (ec) return;
          ++accepted_;
          held_.push_back(std::move(socket));  // open, and never read
          Accept();
        });
  }

  asio::io_context io_;
  asio::executor_work_guard<asio::io_context::executor_type> work_ =
      asio::make_work_guard(io_);
  asio::ip::tcp::acceptor acceptor_{io_};
  std::vector<asio::ip::tcp::socket> held_;
  std::atomic<int> accepted_ = 0;
  std::thread thread_;
};

TEST(WscLinkSilenceTest, GivesUpOnASilentNextHopAndConnectsAgain) {
  SilentNextHop next;
  SystemClock clock;
  Metrics metrics;
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  WscLink link(
      io.get_executor(), clock,
      {.url = next.Url(), .self = "B", .silence = absl::Milliseconds(300)},
      metrics);
  std::thread runner([&io] { io.run(); });
  const auto sink = std::make_shared<WaitingSink>();
  link.Submit(Routed(Channels(5, wsc::Protocol::kSacn, wsc::flags::kAck),
                     SourceId{1}, {}, sink));
  const WaitingSink::Result result = sink->WaitResult();
  EXPECT_EQ(result.id, 5u);
  EXPECT_EQ(wsc::GetErrorCode(result.status), wsc::ErrorCode::kNoRoute);
  EXPECT_EQ(result.status.message(), "the next hop went silent");
  // The link tries again once its retry time has passed.
  absl::SleepFor(WscLink::kFirstRetry);
  link.Submit(Routed(Channels(6), SourceId{1}, {}, sink));
  for (absl::Time end = absl::Now() + kWait;
       next.accepted() < 2 && absl::Now() < end;) {
    absl::SleepFor(absl::Milliseconds(10));
  }
  EXPECT_EQ(next.accepted(), 2);
  link.RemoveSource(SourceId{1});
  work.reset();
  io.stop();
  runner.join();
}

TEST(WscLinkSilenceTest, GivesUpWhatWaitsWhenTheNextHopCloses) {
  SilentNextHop next;
  SystemClock clock;
  Metrics metrics;
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  WscLink link(io.get_executor(), clock, {.url = next.Url(), .self = "B"},
               metrics);
  std::thread runner([&io] { io.run(); });
  const auto sink = std::make_shared<WaitingSink>();
  link.Submit(Routed(Channels(8, wsc::Protocol::kSacn, wsc::flags::kAck),
                     SourceId{1}, {}, sink));
  for (absl::Time end = absl::Now() + kWait;
       next.accepted() < 1 && absl::Now() < end;) {
    absl::SleepFor(absl::Milliseconds(10));
  }
  next.CloseAll();
  const WaitingSink::Result result = sink->WaitResult();
  EXPECT_EQ(result.id, 8u);
  EXPECT_EQ(wsc::GetErrorCode(result.status), wsc::ErrorCode::kNoRoute);
  EXPECT_EQ(result.status.message(), "the next hop closed the link");
  link.RemoveSource(SourceId{1});
  work.reset();
  io.stop();
  runner.join();
}

// Passes the WebSocket handshake between a link and the server at `port`,
// then reads nothing more, like a next hop behind a bad Wi-Fi.
class StalledRelay {
 public:
  explicit StalledRelay(uint16_t port)
      : acceptor_(io_, {asio::ip::make_address_v4("127.0.0.1"), 0}) {
    acceptor_.set_option(asio::socket_base::receive_buffer_size(4096));
    thread_ = std::thread([this, port] {
      std::string head;
      acceptor_.accept(link_);
      next_.connect({asio::ip::make_address_v4("127.0.0.1"), port});
      asio::read_until(link_, asio::dynamic_buffer(head), "\r\n\r\n");
      asio::write(next_, asio::buffer(head));
      head.clear();
      asio::read_until(next_, asio::dynamic_buffer(head), "\r\n\r\n");
      asio::write(link_, asio::buffer(head));
    });
  }
  ~StalledRelay() { thread_.join(); }
  StalledRelay(const StalledRelay&) = delete;
  StalledRelay& operator=(const StalledRelay&) = delete;

  [[nodiscard]] std::string Url() const {
    return absl::StrCat("ws://127.0.0.1:", acceptor_.local_endpoint().port());
  }

 private:
  asio::io_context io_;
  asio::ip::tcp::acceptor acceptor_;
  asio::ip::tcp::socket link_{io_};
  asio::ip::tcp::socket next_{io_};
  std::thread thread_;
};

TEST(WscLinkSilenceTest, DropsWhatASlowNextHopDoesNotTake) {
  Harness next;
  StalledRelay relay(next.port());
  SystemClock clock;
  Metrics metrics;
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  WscLink link(io.get_executor(), clock,
               {.url = relay.Url(), .self = "B", .silence = absl::Minutes(1)},
               metrics);
  std::thread runner([&io] { io.run(); });
  const auto sink = std::make_shared<WaitingSink>();
  const std::vector<uint8_t> levels(512, 9);
  const std::vector<uint8_t> packet = EncodeOrDie(
      {.header = {.flags = wsc::flags::kTransport | wsc::flags::kGateway |
                           wsc::flags::kAck,
                  .id = 8},
       .transport = wsc::TransportDescriptor{.protocol = wsc::Protocol::kSacn,
                                             .iface = wsc::Iface::kUdp,
                                             .addr_type = wsc::AddrType::kNone,
                                             .addr_data = {},
                                             .params = {}},
       .body = wsc::StreamChannels{
           .universe = 1, .start_channel = 1, .values = levels}});
  // More than the kernel buffers, spread out so that the link opens first.
  Counter& sent = metrics.At({"outputs", "wsc", "sent"});
  link.Submit(Routed(packet, SourceId{1}, {}, sink));
  for (absl::Time end = absl::Now() + kWait;
       sent.value() == 0 && absl::Now() < end;) {
    absl::SleepFor(absl::Milliseconds(5));
  }
  for (int i = 0; i < 20000; ++i) {
    link.Submit(Routed(packet, SourceId{1}, {}, sink));
  }
  const WaitingSink::Result result = sink->WaitResult();
  EXPECT_EQ(result.id, 8u);
  EXPECT_EQ(wsc::GetErrorCode(result.status), wsc::ErrorCode::kNoRoute);
  EXPECT_EQ(result.status.message(), "next hop too slow");
  EXPECT_GT(metrics.At({"outputs", "wsc", "dropped"}).value(), 0u);
  work.reset();
  io.stop();
  runner.join();
}

class WscLinkWithoutNextHopTest : public WscLinkTest {
 protected:
  WscLinkWithoutNextHopTest() : WscLinkTest("ws://127.0.0.1:1") {}
};

TEST_F(WscLinkWithoutNextHopTest, AnswersNoRouteWhenItCannotConnect) {
  link_.Submit(Routed(Channels(5, wsc::Protocol::kSacn, wsc::flags::kAck),
                      SourceId{1}, {}, sink_));
  const WaitingSink::Result result = sink_->WaitResult();
  EXPECT_EQ(result.id, 5u);
  EXPECT_EQ(wsc::GetErrorCode(result.status), wsc::ErrorCode::kNoRoute);
}

}  // namespace
}  // namespace wsc_server

// The WebSocket endpoint over loopback, with libdatachannel's client
// (CODING.org: real sockets only in tests/).
#include "libwsc_server/ws_server.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/packet.h"
#include "libwsc/testing/packets.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "rtc/rtc.h"
#include "src/memory/frame_pool.h"
#include "src/routing/router.h"
#include "tests/ws_client.h"
#include "tests/ws_harness.h"

namespace wsc_server {
namespace {

class WsServerTest : public testing::Test {
 protected:
  Harness harness_;
};

TEST_F(WsServerTest, AnswersAKeepaliveOverWebSocket) {
  Client client(harness_.Url());
  ASSERT_TRUE(client.WaitOpen());
  client.Send(Keepalive(42));
  ASSERT_TRUE(client.WaitReceived(1));
  const wsc::Packet reply = client.Received(0);
  const auto& answer = std::get<wsc::StateAnswer>(reply.body);
  EXPECT_EQ(answer.query_id, 42u);
  EXPECT_EQ(answer.status, wsc::AnswerStatus::kSuccess);
  const std::vector<WsServer::SessionInfo> sessions =
      harness_.server().Sessions();
  ASSERT_EQ(sessions.size(), 1u);
  EXPECT_EQ(sessions[0].transport,
            WsServer::SessionInfo::Transport::kWebSocket);
  EXPECT_THAT(sessions[0].peer, testing::StartsWith("127.0.0.1:"));
  EXPECT_NE(sessions[0].since, absl::Time());
}

TEST_F(WsServerTest, ForgetsTheSessionWhenItsClientGoes) {
  {
    Client client(harness_.Url());
    ASSERT_TRUE(client.WaitOpen());
    client.Send(Keepalive(1));
    ASSERT_TRUE(client.WaitReceived(1));
    ASSERT_EQ(harness_.server().Sessions().size(), 1u);
  }
  // The session goes first, then the router takes its source out.
  for (int i = 0; i < 500 && (!harness_.server().Sessions().empty() ||
                              harness_.sacn().Removed().empty());
       ++i) {
    absl::SleepFor(absl::Milliseconds(10));
  }
  EXPECT_THAT(harness_.server().Sessions(), testing::IsEmpty());
  // Its handler went with it: the router took the source out.
  EXPECT_THAT(harness_.sacn().Removed(), testing::SizeIs(1));
}

TEST_F(WsServerTest, FailsWhenThePortIsTaken) {
  asio::io_context io;
  const SystemClock clock;
  FramePool pool(clock);
  const auto second =
      WsServer::Create({.port = harness_.port(), .bind_address = "127.0.0.1"},
                       io.get_executor(), nullptr, pool, clock);
  EXPECT_EQ(second.status().code(), absl::StatusCode::kUnavailable);
}

TEST(WsServerLimitsTest, ClosesAWebSocketThatStartsNoSession) {
  Harness harness({.port = 0,
                   .bind_address = "",
                   .max_connections = 256,
                   .idle_timeout = absl::Milliseconds(200)});
  Client client(harness.Url());
  ASSERT_TRUE(client.WaitOpen());
  EXPECT_TRUE(client.WaitClosed());
}

TEST(WsServerLimitsTest, ClosesConnectionsOverTheLimit) {
  Harness harness({.port = 0,
                   .bind_address = "",
                   .max_connections = 1,
                   .idle_timeout = absl::Seconds(10)});
  Client first(harness.Url());
  ASSERT_TRUE(first.WaitOpen());
  Client second(harness.Url());
  EXPECT_TRUE(second.WaitClosed());
  first.Send(Keepalive(1));
  EXPECT_TRUE(first.WaitReceived(1));
}

TEST_F(WsServerTest, RoutesForwardedPacketsAndAcknowledges) {
  Client client(harness_.Url());
  ASSERT_TRUE(client.WaitOpen());
  client.Send(Channels(5, wsc::Protocol::kSacn, wsc::flags::kAck));
  ASSERT_TRUE(client.WaitReceived(1));
  const wsc::Packet reply = client.Received(0);
  EXPECT_EQ(std::get<wsc::StateAnswer>(reply.body).query_id, 5u);
  // The session submitted before it answered, on the same strand.
  ASSERT_EQ(harness_.sacn().submitted.size(), 1u);
  EXPECT_EQ(harness_.sacn().submitted[0].packet.header.id, 5u);
}

// A frame the pool has no room for is not lost silently: its sender gets
// STATE_ERROR with the packet's id.
TEST(WsServerLimitsTest, AnswersAFrameThePoolHasNoRoomFor) {
  Harness harness({}, {.max_pool_bytes = 0});
  Client client(harness.Url());
  ASSERT_TRUE(client.WaitOpen());
  client.Send(Channels(7, wsc::Protocol::kSacn, wsc::flags::kAck));
  ASSERT_TRUE(client.WaitReceived(1));
  const wsc::Packet reply = client.Received(0);
  EXPECT_EQ(reply.header.id, 7u);
  EXPECT_EQ(std::get<wsc::StateError>(reply.body).code,
            wsc::ErrorCode::kConfigError);
  EXPECT_THAT(harness.sacn().submitted, testing::IsEmpty());
}

TEST_F(WsServerTest, ClosesConnectionsToOtherPaths) {
  Client client(harness_.Url("/other"));
  EXPECT_TRUE(client.WaitClosed());
}

TEST_F(WsServerTest, GivesTheSessionTheServersInVia) {
  Client client(harness_.Url("/ws?via=a,b"));
  ASSERT_TRUE(client.WaitOpen());
  client.Send(Keepalive(1));
  ASSERT_TRUE(client.WaitReceived(1));
  EXPECT_THAT(harness_.origins(),
              testing::ElementsAre(testing::Field(
                  &SessionOrigin::via, testing::ElementsAre("a", "b"))));
}

TEST_F(WsServerTest, TellsTheSessionThatItComesFromAPeer) {
  Client client(harness_.Url("/ws?via=a&peer=1"));
  ASSERT_TRUE(client.WaitOpen());
  client.Send(Keepalive(1));
  ASSERT_TRUE(client.WaitReceived(1));
  EXPECT_THAT(
      harness_.origins(),
      testing::ElementsAre(testing::AllOf(
          testing::Field(&SessionOrigin::via, testing::ElementsAre("a")),
          testing::Field(&SessionOrigin::from_peer, true))));
}

TEST_F(WsServerTest, ClosesConnectionsWithOtherQueries) {
  for (const std::string_view path :
       {"/ws?other=a", "/ws?via=", "/ws?via=a,", "/ws?via=&peer=1"}) {
    Client client(harness_.Url(path));
    EXPECT_TRUE(client.WaitClosed()) << path;
  }
}

}  // namespace
}  // namespace wsc_server

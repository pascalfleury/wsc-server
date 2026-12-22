// WebRTC sessions over loopback: a libdatachannel client signals on /ws and
// talks WSC over data channels, like the reference JS client.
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

#include "absl/container/flat_hash_map.h"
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
#include "libwsc_server/ws_server.h"
#include "nlohmann/json.hpp"
#include "rtc/rtc.h"
#include "src/memory/frame_pool.h"
#include "src/routing/router.h"
#include "tests/rtc_client.h"
#include "tests/ws_client.h"
#include "tests/ws_harness.h"

namespace wsc_server {
namespace {

using Json = nlohmann::json;

// A client whose data channels are open. Retries once: with client and
// server in one process, usrsctp occasionally fails to bind a new connection's
// socket while an earlier one is still closing ("Could not bind usrsctp
// socket, errno=98", about 1 in 100 under ThreadSanitizer); the connection
// then fails and a real client reconnects.
std::unique_ptr<RtcClient> Connect(const std::string& url,
                                   const std::vector<std::string>& labels) {
  for (int attempt = 0; attempt < 2; ++attempt) {
    auto client = std::make_unique<RtcClient>(url, labels);
    if (client->WaitOpen(labels.size())) return client;
  }
  ADD_FAILURE() << "data channels did not open";
  return nullptr;
}

class WebRtcTest : public testing::Test {
 protected:
  // The first WebRTC handshake in a process pays a one-time setup in the
  // crypto library: ~10 s under ThreadSanitizer, where it occasionally times
  // out. One throwaway connection here keeps that out of the tests.
  static void SetUpTestSuite() {
    Harness warm_up;
    RtcClient client(warm_up.Url(), {"WSC!DC:STATE_QUERY"});
    (void)client.WaitOpen(1, absl::Seconds(60));  // the result does not matter
  }

  Harness harness_;
};

TEST_F(WebRtcTest, AnswersOnTheChannelOfTheReplyType) {
  const auto client_ptr =
      Connect(harness_.Url(), {"WSC!DC:STATE_QUERY", "WSC!DC:STATE_ANSWER"});
  ASSERT_NE(client_ptr, nullptr);
  RtcClient& client = *client_ptr;
  client.Send("WSC!DC:STATE_QUERY", Keepalive(42));
  ASSERT_TRUE(client.WaitReceived(1));
  const auto [label, bytes] = client.Received(0);
  EXPECT_EQ(label, "WSC!DC:STATE_ANSWER");
  const wsc::Packet reply = wsc::Decode(bytes).value();
  EXPECT_EQ(std::get<wsc::StateAnswer>(reply.body).query_id, 42u);
  const std::vector<WsServer::SessionInfo> sessions =
      harness_.server().Sessions();
  ASSERT_EQ(sessions.size(), 1u);  // one peer: one session
  EXPECT_EQ(sessions[0].transport, WsServer::SessionInfo::Transport::kWebRtc);
  EXPECT_THAT(sessions[0].peer, testing::StartsWith("127.0.0.1:"));
}

TEST_F(WebRtcTest, ChannelsOfOnePeerShareOneSession) {
  const auto client_ptr = Connect(
      harness_.Url(), {"WSC!DC:STREAM_CHANNELS", "WSC!DC:STATE_ANSWER"});
  ASSERT_NE(client_ptr, nullptr);
  RtcClient& client = *client_ptr;
  client.Send("WSC!DC:STREAM_CHANNELS",
              Channels(5, wsc::Protocol::kSacn, wsc::flags::kAck));
  ASSERT_TRUE(client.WaitReceived(1));
  const auto [label, bytes] = client.Received(0);
  EXPECT_EQ(label, "WSC!DC:STATE_ANSWER");
  EXPECT_EQ(
      std::get<wsc::StateAnswer>(wsc::Decode(bytes).value().body).query_id, 5u);
  // The session submitted before it answered, on the same strand.
  ASSERT_EQ(harness_.sacn().submitted.size(), 1u);
}

TEST_F(WebRtcTest, SingleSpecStyleChannelGetsTheAnswersToo) {
  const auto client_ptr = Connect(harness_.Url(), {"WSC!DC!1732600000000"});
  ASSERT_NE(client_ptr, nullptr);
  RtcClient& client = *client_ptr;
  client.Send("WSC!DC!1732600000000", Keepalive(7));
  ASSERT_TRUE(client.WaitReceived(1));
  EXPECT_EQ(client.Received(0).first, "WSC!DC!1732600000000");
}

// Room for one WebSocket and its peer: while that peer's session starts,
// another WebSocket finds no room.
TEST(WebRtcLimitsTest, CountsThePeerThatStarts) {
  Harness harness({.port = 0,
                   .bind_address = "",
                   .max_connections = 2,
                   .idle_timeout = absl::Seconds(20)},
                  {}, absl::Seconds(1));
  const RtcClient first(harness.Url(), {"WSC!DC:STATE_QUERY"});
  // The offer follows within milliseconds; its session takes a second.
  absl::SleepFor(absl::Milliseconds(500));
  ASSERT_THAT(harness.origins(), testing::IsEmpty());
  Client second(harness.Url());
  EXPECT_TRUE(second.WaitClosed());
}

// A peer that opens no WSC channel starts no session timeout: the idle
// check closes it.
TEST(WebRtcLimitsTest, ClosesAPeerWithoutAWscChannel) {
  Harness harness({.port = 0,
                   .bind_address = "",
                   .max_connections = 256,
                   .idle_timeout = absl::Milliseconds(300)});
  RtcClient client(harness.Url(), {"chat"});
  bool seen = false;
  for (int i = 0; i < 3000 && !seen; ++i) {
    seen = !harness.server().Sessions().empty();
    if (!seen) absl::SleepFor(absl::Milliseconds(10));
  }
  ASSERT_TRUE(seen) << "no peer connection";
  for (int i = 0; i < 300 && !harness.server().Sessions().empty(); ++i) {
    absl::SleepFor(absl::Milliseconds(10));
  }
  EXPECT_THAT(harness.server().Sessions(), testing::IsEmpty());
}

}  // namespace
}  // namespace wsc_server

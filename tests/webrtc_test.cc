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
#include "tests/ws_harness.h"

namespace wsc_server {
namespace {

// Upper bound only; handshakes take ~30 ms (~40 ms under ThreadSanitizer,
// after the warm-up in SetUpTestSuite).
constexpr absl::Duration kWait = absl::Seconds(10);

using Json = nlohmann::json;

// A WebRTC client: signalling over a WebSocket, then WSC over data channels.
class RtcClient {
 public:
  RtcClient(const std::string& url, std::vector<std::string> labels)
      : labels_(std::move(labels)), ws_(rtcCreateWebSocket(url.c_str())) {
    rtcSetUserPointer(ws_, this);
    rtcSetOpenCallback(
        ws_, [](int, void* p) { static_cast<RtcClient*>(p)->Offer(); });
    rtcSetMessageCallback(ws_, [](int, const char* data, int size, void* p) {
      if (size < 0) static_cast<RtcClient*>(p)->OnSignal(data);
    });
  }
  ~RtcClient() {
    for (const auto& [label, dc] : channels_) rtcDeleteDataChannel(dc);
    if (pc_ >= 0) rtcDeletePeerConnection(pc_);
    rtcDeleteWebSocket(ws_);
  }

  bool WaitOpen(size_t n, absl::Duration wait = kWait) {
    absl::MutexLock lock(mutex_);
    auto done = [this, n] { return open_ >= n; };
    return mutex_.AwaitWithTimeout(absl::Condition(&done), wait);
  }
  bool WaitReceived(size_t n) {
    absl::MutexLock lock(mutex_);
    auto done = [this, n] { return received_.size() >= n; };
    return mutex_.AwaitWithTimeout(absl::Condition(&done), kWait);
  }

  void Send(std::string_view label, std::span<const uint8_t> bytes) {
    rtcSendMessage(channels_.at(std::string(label)),
                   reinterpret_cast<const char*>(bytes.data()),
                   static_cast<int>(bytes.size()));
  }

  // The n-th received packet and the label of the channel it came on.
  std::pair<std::string, std::vector<uint8_t>> Received(size_t n) {
    absl::MutexLock lock(mutex_);
    return received_.at(n);
  }

 private:
  void Offer() {
    rtcConfiguration config{};
    pc_ = rtcCreatePeerConnection(&config);
    rtcSetUserPointer(pc_, this);
    rtcSetLocalDescriptionCallback(
        pc_, [](int, const char* sdp, const char* type, void* p) {
          auto* self = static_cast<RtcClient*>(p);
          const std::string text =
              Json{{"type", "offer"}, {"offer", {{"type", type}, {"sdp", sdp}}}}
                  .dump();
          rtcSendMessage(self->ws_, text.c_str(), -1);
        });
    rtcSetLocalCandidateCallback(
        pc_, [](int, const char* cand, const char* mid, void* p) {
          auto* self = static_cast<RtcClient*>(p);
          const std::string text =
              Json{{"type", "ice"},
                   {"candidate", {{"candidate", cand}, {"sdpMid", mid}}}}
                  .dump();
          rtcSendMessage(self->ws_, text.c_str(), -1);
        });
    for (const std::string& label : labels_) {
      const int dc = rtcCreateDataChannel(pc_, label.c_str());
      channels_.emplace(label, dc);
      labels_by_id_.emplace(dc, label);
      rtcSetUserPointer(dc, this);
      rtcSetOpenCallback(dc, [](int, void* p) {
        auto* self = static_cast<RtcClient*>(p);
        absl::MutexLock lock(self->mutex_);
        ++self->open_;
      });
      rtcSetMessageCallback(dc, [](int id, const char* data, int size,
                                   void* p) {
        if (size < 0) return;
        auto* self = static_cast<RtcClient*>(p);
        absl::MutexLock lock(self->mutex_);
        self->received_.emplace_back(self->labels_by_id_.at(id),
                                     std::vector<uint8_t>(data, data + size));
      });
    }
  }

  void OnSignal(const char* text) {
    const Json json = Json::parse(text, nullptr, false);
    if (!json.is_object() || !json.contains("type")) return;
    if (json["type"] == "answer") {
      const std::string sdp = json["answer"]["sdp"].get<std::string>();
      rtcSetRemoteDescription(pc_, sdp.c_str(), "answer");
    } else if (json["type"] == "ice") {
      const std::string cand =
          json["candidate"]["candidate"].get<std::string>();
      const std::string mid = json["candidate"]["sdpMid"].get<std::string>();
      rtcAddRemoteCandidate(pc_, cand.c_str(), mid.c_str());
    }
  }

  // Written before any data channel callback can run, then read-only.
  std::vector<std::string> labels_;
  absl::flat_hash_map<std::string, int> channels_;
  absl::flat_hash_map<int, std::string> labels_by_id_;
  int ws_;
  int pc_ = -1;

  absl::Mutex mutex_;
  size_t open_ ABSL_GUARDED_BY(mutex_) = 0;
  std::vector<std::pair<std::string, std::vector<uint8_t>>> received_
      ABSL_GUARDED_BY(mutex_);
};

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

}  // namespace
}  // namespace wsc_server

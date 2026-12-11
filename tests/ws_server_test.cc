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
#include "tests/ws_harness.h"

namespace wsc_server {
namespace {

constexpr absl::Duration kWait = absl::Seconds(5);

// A libdatachannel WebSocket client that records what it receives.
class Client {
 public:
  explicit Client(const std::string& url)
      : ws_(rtcCreateWebSocket(url.c_str())) {
    rtcSetUserPointer(ws_, this);
    rtcSetOpenCallback(ws_, [](int, void* p) {
      auto* self = static_cast<Client*>(p);
      absl::MutexLock lock(self->mutex_);
      self->open_ = true;
    });
    rtcSetClosedCallback(ws_, [](int, void* p) {
      auto* self = static_cast<Client*>(p);
      absl::MutexLock lock(self->mutex_);
      self->closed_ = true;
    });
    rtcSetMessageCallback(ws_, [](int, const char* data, int size, void* p) {
      if (size < 0) return;
      auto* self = static_cast<Client*>(p);
      absl::MutexLock lock(self->mutex_);
      self->received_.emplace_back(data, data + size);
    });
  }
  ~Client() { rtcDeleteWebSocket(ws_); }

  bool WaitOpen() {
    return Wait([this] { return open_; });
  }
  bool WaitClosed() {
    return Wait([this] { return closed_; });
  }
  bool WaitReceived(size_t n) {
    return Wait([this, n] { return received_.size() >= n; });
  }

  void Send(std::span<const uint8_t> bytes) {
    rtcSendMessage(ws_, reinterpret_cast<const char*>(bytes.data()),
                   static_cast<int>(bytes.size()));
  }

  // The n-th received packet, decoded; its views point into this client.
  wsc::Packet Received(size_t n) {
    absl::MutexLock lock(mutex_);
    return wsc::Decode(received_.at(n)).value();
  }

 private:
  template <typename F>
  bool Wait(F done) {
    absl::MutexLock lock(mutex_);
    return mutex_.AwaitWithTimeout(absl::Condition(&done), kWait);
  }

  int ws_;
  absl::Mutex mutex_;
  bool open_ ABSL_GUARDED_BY(mutex_) = false;
  bool closed_ ABSL_GUARDED_BY(mutex_) = false;
  std::vector<std::vector<uint8_t>> received_ ABSL_GUARDED_BY(mutex_);
};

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

TEST_F(WsServerTest, ClosesConnectionsToOtherPaths) {
  Client client(harness_.Url("/other"));
  EXPECT_TRUE(client.WaitClosed());
}

}  // namespace
}  // namespace wsc_server

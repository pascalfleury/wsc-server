#ifndef WSC_SERVER_TESTS_WS_HARNESS_H_
#define WSC_SERVER_TESTS_WS_HARNESS_H_

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "gtest/gtest.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/packet_handler.h"
#include "libwsc_server/ws_server.h"
#include "src/memory/frame_pool.h"
#include "src/routing/routed_session.h"
#include "src/routing/router.h"
#include "testing/fake_output_adapter.h"

namespace wsc_server {

// Stops libdatachannel's threads before static destructors run.
class RtcEnvironment final : public testing::Environment {
 public:
  void TearDown() override { WsServer::ShutdownLibrary(); }
};
inline const auto* const kRtcEnvironment = testing::AddGlobalTestEnvironment(
    new RtcEnvironment);  // NOLINT: gtest owns it

// A WsServer on a free loopback port, with its io_context threads and a fake
// sACN adapter behind the router.
class Harness {
 public:
  explicit Harness(WsServer::Options options = {}, FramePoolOptions pool = {},
                   absl::Duration session_start = absl::ZeroDuration())
      : pool_(clock_, pool) {
    EXPECT_TRUE(router_.Register(sacn_).ok());
    for (int i = 0; i < 2; ++i) threads_.emplace_back([this] { io_.run(); });
    options.port = 0;
    options.bind_address = "127.0.0.1";
    absl::StatusOr<std::unique_ptr<WsServer>> server = WsServer::Create(
        options, io_.get_executor(),
        [this, session_start](const SessionOrigin& origin) {
          absl::SleepFor(session_start);
          absl::MutexLock lock(mutex_);
          origins_.push_back(origin);
          return std::make_unique<RoutedSession>(router_);
        },
        pool_, clock_);
    EXPECT_TRUE(server.ok()) << server.status();
    if (server.ok()) server_ = *std::move(server);
  }
  ~Harness() {
    server_.reset();
    work_.reset();
    io_.stop();
    for (std::thread& t : threads_) t.join();
  }

  Harness(const Harness&) = delete;
  Harness& operator=(const Harness&) = delete;

  [[nodiscard]] uint16_t port() const { return server_->port(); }
  [[nodiscard]] std::string Url(std::string_view path = "/ws") const {
    return absl::StrCat("ws://127.0.0.1:", server_->port(), path);
  }
  WsServer& server() { return *server_; }
  FakeOutputAdapter& sacn() { return sacn_; }
  // The origins of the sessions started so far.
  std::vector<SessionOrigin> origins() const {
    absl::MutexLock lock(mutex_);
    return origins_;
  }

 private:
  SystemClock clock_;
  FakeOutputAdapter sacn_{wsc::Protocol::kSacn, {wsc::Iface::kUdp}};
  Router router_;
  FramePool pool_;
  asio::io_context io_;
  std::optional<asio::executor_work_guard<asio::io_context::executor_type>>
      work_{asio::make_work_guard(io_)};
  std::vector<std::thread> threads_;
  mutable absl::Mutex mutex_;
  std::vector<SessionOrigin> origins_ ABSL_GUARDED_BY(mutex_);
  std::unique_ptr<WsServer> server_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_TESTS_WS_HARNESS_H_

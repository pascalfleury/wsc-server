// Restarts of the whole server in its process (D-40) with WSC clients
// connected over loopback.
#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <system_error>
#include <thread>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "gtest/gtest.h"
#include "libwsc/testing/packets.h"
#include "src/core/app.h"
#include "tests/ws_client.h"

namespace wsc_server {
namespace {

class AppRestartTest : public testing::Test {
 protected:
  void SetUp() override {
    dir_ = std::filesystem::path(testing::TempDir()) / "wsc_app_restart";
    std::filesystem::remove_all(dir_, ignored_);
  }
  void TearDown() override { std::filesystem::remove_all(dir_, ignored_); }

  std::filesystem::path dir_;
  std::error_code ignored_;
};

bool WaitForGeneration(const App& app, uint64_t n) {
  for (int i = 0; i < 1000 && app.generation() < n; ++i) {
    absl::SleepFor(absl::Milliseconds(10));
  }
  return app.generation() >= n;
}

TEST_F(AppRestartTest, RestartsWithSessionsOpen) {
  const auto app = App::Create(
      {.state_dir = dir_,
       .cfg_flags = {
           {"server",
            {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}}}});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  absl::Status result;
  std::thread runner([&] { result = (*app)->Run(stop.get_token()); });

  constexpr int kRestarts = 10;
  for (uint64_t generation = 1; generation <= kRestarts; ++generation) {
    ASSERT_TRUE(WaitForGeneration(**app, generation));
    const auto port = (*app)->info().Get("/server/port").value().get<int>();
    Client client(absl::StrCat("ws://127.0.0.1:", port, "/ws"));
    ASSERT_TRUE(client.WaitOpen());
    client.Send(Keepalive(generation));
    ASSERT_TRUE(client.WaitReceived(1));  // a live session
    (*app)->RequestRestart();
    EXPECT_TRUE(client.WaitClosed());  // the restart ends it
  }
  ASSERT_TRUE(WaitForGeneration(**app, kRestarts + 1));
  stop.request_stop();
  runner.join();
  EXPECT_TRUE(result.ok()) << result;
}

// The change stream sends a node when its value differs: a node must read
// the same while nothing changes.
TEST_F(AppRestartTest, InfoReadsTheSameWhileNothingChanges) {
  const auto app = App::Create(
      {.state_dir = dir_,
       .cfg_flags = {
           {"server",
            {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}}}});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  absl::Status result;
  std::thread runner([&] { result = (*app)->Run(stop.get_token()); });
  ASSERT_TRUE(WaitForGeneration(**app, 1));
  const auto port = (*app)->info().Get("/server/port").value().get<int>();
  Client client(absl::StrCat("ws://127.0.0.1:", port, "/ws"));
  ASSERT_TRUE(client.WaitOpen());
  client.Send(Keepalive(1));
  ASSERT_TRUE(client.WaitReceived(1));

  const config::Json first = (*app)->info().Get("/sessions").value();
  absl::SleepFor(absl::Milliseconds(50));
  EXPECT_EQ((*app)->info().Get("/sessions").value(), first);
  EXPECT_EQ(first.size(), 1u);
  stop.request_stop();
  runner.join();
  EXPECT_TRUE(result.ok()) << result;
}

}  // namespace
}  // namespace wsc_server

#include "src/platform/foreground.h"

#ifndef _WIN32
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <array>
#include <cerrno>
#include <csignal>
#include <stop_token>

#include "absl/status/status.h"
#include "absl/synchronization/notification.h"
#include "absl/time/time.h"
#include "gtest/gtest.h"
#include "src/platform/service.h"

namespace wsc_server {
namespace {

#ifndef _WIN32
TEST(IgnoreBrokenPipesTest, AWriteToAClosedSocketFailsInsteadOfKilling) {
  IgnoreBrokenPipes();
  std::array<int, 2> sockets{};
  ASSERT_EQ(socketpair(AF_UNIX, SOCK_STREAM, 0, sockets.data()), 0);
  close(sockets[1]);
  const char byte = 1;
  EXPECT_EQ(send(sockets[0], &byte, 1, 0), -1);
  EXPECT_EQ(errno, EPIPE);
  close(sockets[0]);
}
#endif

TEST(RunInForegroundTest, ReturnsTheStatusOfRun) {
  const absl::Status status = RunInForeground(
      [](std::stop_token) { return absl::AbortedError("from run"); });
  EXPECT_EQ(status, absl::AbortedError("from run"));
}

TEST(RunInForegroundTest, DoesNotRequestStopWithoutASignal) {
  bool stop_requested = true;
  const absl::Status status =
      RunInForeground([&stop_requested](std::stop_token stop) {
        stop_requested = stop.stop_requested();
        return absl::OkStatus();
      });
  EXPECT_TRUE(status.ok()) << status;
  EXPECT_FALSE(stop_requested);
}

TEST(RunInForegroundTest, RequestsStopOnSigterm) {
  bool stopped = false;
  const absl::Status status = RunInForeground([&stopped](std::stop_token stop) {
    absl::Notification notified;
    const std::stop_callback on_stop(stop, [&notified] { notified.Notify(); });
    std::raise(SIGTERM);
    stopped = notified.WaitForNotificationWithTimeout(absl::Seconds(10));
    return absl::OkStatus();
  });
  EXPECT_TRUE(status.ok()) << status;
  EXPECT_TRUE(stopped);
}

}  // namespace
}  // namespace wsc_server

// Linux (systemd) and macOS (launchd) services: both stop the server with
// SIGTERM, so it runs in the foreground mode.
#include <csignal>
#include <stop_token>

#include "absl/functional/function_ref.h"
#include "absl/status/status.h"
#include "src/platform/foreground.h"
#include "src/platform/service.h"

namespace wsc_server {

absl::Status RunService(absl::FunctionRef<absl::Status(std::stop_token)> run) {
  return RunInForeground(run);
}

void IgnoreBrokenPipes() { std::signal(SIGPIPE, SIG_IGN); }

}  // namespace wsc_server

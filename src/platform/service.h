#ifndef WSC_SERVER_SRC_PLATFORM_SERVICE_H_
#define WSC_SERVER_SRC_PLATFORM_SERVICE_H_

#include <stop_token>

#include "absl/functional/function_ref.h"
#include "absl/status/status.h"

namespace wsc_server {

// Runs `run` on the calling thread until the OS asks the server to stop,
// then requests stop on its token, and returns what `run` returns. Under the
// Windows service manager this is the service's main; otherwise it is the
// foreground mode (RunInForeground): systemd and launchd stop a service
// with SIGTERM. The packages install the service (PLATFORM.org "Service").
absl::Status RunService(absl::FunctionRef<absl::Status(std::stop_token)> run);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_PLATFORM_SERVICE_H_

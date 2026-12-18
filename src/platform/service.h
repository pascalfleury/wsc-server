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

// Makes a write to a closed socket fail with EPIPE instead of killing the
// process with SIGPIPE: libraries such as EtcPal send without MSG_NOSIGNAL,
// so a peer that goes away would end the server. Call it before any thread
// starts. Nothing to do on Windows.
void IgnoreBrokenPipes();

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_PLATFORM_SERVICE_H_

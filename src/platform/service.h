#ifndef WSC_SERVER_SRC_PLATFORM_SERVICE_H_
#define WSC_SERVER_SRC_PLATFORM_SERVICE_H_

#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

#include "absl/functional/function_ref.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace wsc_server {

// The OS service that runs the server (F-81, PLATFORM.org "Service").
inline constexpr std::string_view kServiceName = "wsc-server";

// What the service runs: the server's executable with `args`, which include
// --state_dir.
struct ServiceSpec {
  std::filesystem::path executable;  // absolute
  std::vector<std::string> args;
};

// The state directory of the service: /var/lib/wsc-server (systemd's
// StateDirectory), /Library/Application Support/wsc-server, or
// %ProgramData%\wsc-server.
absl::StatusOr<std::filesystem::path> ServiceStateDir();

// The path of the running executable.
absl::StatusOr<std::filesystem::path> CurrentExecutable();

// The service definitions, for each OS's service manager.
std::string SystemdUnit(const ServiceSpec& spec);
std::string LaunchdPlist(const ServiceSpec& spec);
std::string WindowsCommandLine(const ServiceSpec& spec);

// Installs the service, starts it, and has it start at boot; replaces an
// installed one. Needs root or an administrator.
absl::Status InstallService(const ServiceSpec& spec);

// Stops the service and removes it; OK when none is installed.
absl::Status UninstallService();

// Runs `run` on the calling thread until the OS asks the server to stop,
// then requests stop on its token, and returns what `run` returns. Under the
// Windows service manager this is the service's main; otherwise it is the
// foreground mode (RunInForeground): systemd and launchd stop a service
// with SIGTERM.
absl::Status RunService(absl::FunctionRef<absl::Status(std::stop_token)> run);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_PLATFORM_SERVICE_H_

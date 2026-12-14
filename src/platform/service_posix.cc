// Linux (systemd) and macOS (launchd) services: both stop the server with
// SIGTERM, so it runs in the foreground mode.
#include <spawn.h>
#include <sys/wait.h>

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stop_token>
#include <string>
#include <system_error>
#include <vector>

#include "absl/functional/function_ref.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "src/platform/foreground.h"
#include "src/platform/service.h"

#if defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

extern char** environ;  // NOLINT(readability-redundant-declaration): POSIX

namespace wsc_server {
namespace {

#if defined(__APPLE__)
constexpr std::string_view kDefinitionDir = "/Library/LaunchDaemons";
constexpr std::string_view kDefinitionSuffix = ".plist";
#else
constexpr std::string_view kDefinitionDir = "/etc/systemd/system";
constexpr std::string_view kDefinitionSuffix = ".service";
#endif

std::filesystem::path DefinitionPath() {
  return std::filesystem::path(kDefinitionDir) /
         absl::StrCat(kServiceName, kDefinitionSuffix);
}

// Runs `argv` (looked up in PATH) and waits for it; fails unless it exits 0.
absl::Status Run(const std::vector<std::string>& argv) {
  std::vector<char*> args;
  args.reserve(argv.size() + 1);
  for (const std::string& arg : argv) {
    args.push_back(const_cast<char*>(arg.c_str()));  // NOLINT: POSIX API
  }
  args.push_back(nullptr);
  pid_t pid = 0;
  if (const int error =
          posix_spawnp(&pid, args[0], nullptr, nullptr, args.data(), environ);
      error != 0) {
    return absl::FailedPreconditionError(absl::StrCat(
        "cannot run ", argv[0], ": ", std::strerror(error)));  // NOLINT
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno != EINTR) {
      return absl::InternalError(absl::StrCat("lost ", argv[0]));
    }
  }
  if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
    return absl::FailedPreconditionError(
        absl::StrCat("\"", absl::StrJoin(argv, " "), "\" failed"));
  }
  return absl::OkStatus();
}

absl::Status Write(const std::filesystem::path& path, const std::string& text) {
  std::ofstream out(path, std::ios::trunc);
  out << text;
  out.close();
  if (!out) {
    return absl::PermissionDeniedError(absl::StrCat(
        "cannot write ", path.string(), ": run as root to install"));
  }
  return absl::OkStatus();
}

}  // namespace

absl::StatusOr<std::filesystem::path> ServiceStateDir() {
#if defined(__APPLE__)
  return std::filesystem::path("/Library/Application Support") / kServiceName;
#else
  return std::filesystem::path("/var/lib") / kServiceName;
#endif
}

absl::StatusOr<std::filesystem::path> CurrentExecutable() {
#if defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::string path(size, '\0');
  if (_NSGetExecutablePath(path.data(), &size) != 0) {
    return absl::InternalError("cannot find the executable");
  }
  path.resize(std::strlen(path.c_str()));
  std::error_code error;
  std::filesystem::path canonical = std::filesystem::canonical(path, error);
#else
  std::error_code error;
  std::filesystem::path canonical =
      std::filesystem::read_symlink("/proc/self/exe", error);
#endif
  if (error) {
    return absl::InternalError(
        absl::StrCat("cannot find the executable: ", error.message()));
  }
  return canonical;
}

absl::Status InstallService(const ServiceSpec& spec) {
#if defined(__APPLE__)
  UninstallService().IgnoreError();  // bootstrap refuses a loaded label
  if (absl::Status status = Write(DefinitionPath(), LaunchdPlist(spec));
      !status.ok()) {
    return status;
  }
  return Run({"launchctl", "bootstrap", "system", DefinitionPath().string()});
#else
  if (absl::Status status = Write(DefinitionPath(), SystemdUnit(spec));
      !status.ok()) {
    return status;
  }
  if (absl::Status status = Run({"systemctl", "daemon-reload"}); !status.ok()) {
    return status;
  }
  // restart: an installed service picks up the new definition.
  if (absl::Status status =
          Run({"systemctl", "enable", absl::StrCat(kServiceName, ".service")});
      !status.ok()) {
    return status;
  }
  return Run({"systemctl", "restart", absl::StrCat(kServiceName, ".service")});
#endif
}

absl::Status UninstallService() {
  std::error_code error;
  if (!std::filesystem::exists(DefinitionPath(), error)) {
    return absl::OkStatus();
  }
#if defined(__APPLE__)
  // Fails when it is not loaded: nothing to stop then.
  Run({"launchctl", "bootout", absl::StrCat("system/", kServiceName)})
      .IgnoreError();
#else
  if (absl::Status status = Run({"systemctl", "disable", "--now",
                                 absl::StrCat(kServiceName, ".service")});
      !status.ok()) {
    return status;
  }
#endif
  if (!std::filesystem::remove(DefinitionPath(), error) && error) {
    return absl::PermissionDeniedError(absl::StrCat(
        "cannot remove ", DefinitionPath().string(), ": ", error.message()));
  }
#if defined(__APPLE__)
  return absl::OkStatus();
#else
  return Run({"systemctl", "daemon-reload"});
#endif
}

absl::Status RunService(absl::FunctionRef<absl::Status(std::stop_token)> run) {
  return RunInForeground(run);
}

}  // namespace wsc_server

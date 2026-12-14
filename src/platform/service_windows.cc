// The Windows service: the service control manager (SCM) starts the server
// through ServiceMain and stops it through the control handler.
// clang-format off: windows.h first.
#include <windows.h>
// clang-format on

#include <cstdlib>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <type_traits>

#include "absl/functional/function_ref.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "src/platform/foreground.h"
#include "src/platform/service.h"

namespace wsc_server {
namespace {

constexpr wchar_t kName[] = L"wsc-server";

struct ScHandleCloser {
  void operator()(SC_HANDLE handle) const { CloseServiceHandle(handle); }
};
using ScHandle =
    std::unique_ptr<std::remove_pointer_t<SC_HANDLE>, ScHandleCloser>;

absl::Status LastError(std::string_view what) {
  const DWORD error = GetLastError();
  if (error == ERROR_ACCESS_DENIED) {
    return absl::PermissionDeniedError(
        absl::StrCat(what, ": run as an administrator"));
  }
  return absl::InternalError(absl::StrCat(what, ": Windows error ", error));
}

std::wstring Wide(const std::string& utf8) {
  const int size = MultiByteToWideChar(
      CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
  std::wstring wide(static_cast<size_t>(size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()),
                      wide.data(), size);
  return wide;
}

// What ServiceMain, which takes no context, works with.
struct Running {
  absl::FunctionRef<absl::Status(std::stop_token)>* run;
  std::stop_source stop;
  SERVICE_STATUS_HANDLE handle = nullptr;
  absl::Status result;
};
Running* running = nullptr;  // set while RunService dispatches

void Report(DWORD state, bool failed = false) {
  SERVICE_STATUS status{};
  status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  status.dwCurrentState = state;
  status.dwControlsAccepted =
      state == SERVICE_RUNNING ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN
                               : 0;
  status.dwWin32ExitCode = failed ? ERROR_SERVICE_SPECIFIC_ERROR : NO_ERROR;
  status.dwServiceSpecificExitCode = failed ? 1 : 0;
  status.dwWaitHint = state == SERVICE_STOP_PENDING ? 10000 : 0;
  SetServiceStatus(running->handle, &status);
}

DWORD WINAPI Control(DWORD control, DWORD /*type*/, LPVOID /*data*/,
                     LPVOID /*context*/) {
  switch (control) {
    case SERVICE_CONTROL_STOP:
    case SERVICE_CONTROL_SHUTDOWN:
      Report(SERVICE_STOP_PENDING);
      running->stop.request_stop();
      return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
      return NO_ERROR;
    default:
      return ERROR_CALL_NOT_IMPLEMENTED;
  }
}

void WINAPI ServiceMain(DWORD /*argc*/, LPWSTR* /*argv*/) {
  running->handle = RegisterServiceCtrlHandlerExW(kName, Control, nullptr);
  if (running->handle == nullptr) {
    running->result = LastError("cannot register the service handler");
    return;
  }
  Report(SERVICE_RUNNING);
  running->result = (*running->run)(running->stop.get_token());
  Report(SERVICE_STOPPED, !running->result.ok());
}

}  // namespace

absl::StatusOr<std::filesystem::path> ServiceStateDir() {
  const char* program_data = std::getenv("ProgramData");  // NOLINT
  if (program_data == nullptr || *program_data == '\0') {
    return absl::NotFoundError("ProgramData is not set");
  }
  return std::filesystem::path(program_data) / kServiceName;
}

absl::StatusOr<std::filesystem::path> CurrentExecutable() {
  std::wstring path(MAX_PATH, L'\0');
  for (;;) {
    const DWORD size = GetModuleFileNameW(nullptr, path.data(),
                                          static_cast<DWORD>(path.size()));
    if (size == 0) return LastError("cannot find the executable");
    if (size < path.size()) {
      path.resize(size);
      return std::filesystem::path(path);
    }
    path.resize(path.size() * 2);
  }
}

absl::Status InstallService(const ServiceSpec& spec) {
  if (absl::Status status = UninstallService(); !status.ok()) return status;
  const ScHandle scm(OpenSCManagerW(
      nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE));
  if (!scm) return LastError("cannot open the service manager");
  const std::wstring command = Wide(WindowsCommandLine(spec));
  // LocalSystem: it can write %ProgramData% and open the COM ports.
  const ScHandle service(
      CreateServiceW(scm.get(), kName, L"Web Show Control (WSC) gateway server",
                     SERVICE_ALL_ACCESS, SERVICE_WIN32_OWN_PROCESS,
                     SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, command.c_str(),
                     nullptr, nullptr, nullptr, nullptr, nullptr));
  if (!service) return LastError("cannot create the service");
  if (!StartServiceW(service.get(), 0, nullptr)) {
    return LastError("cannot start the service");
  }
  return absl::OkStatus();
}

absl::Status UninstallService() {
  const ScHandle scm(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT));
  if (!scm) return LastError("cannot open the service manager");
  const ScHandle service(OpenServiceW(
      scm.get(), kName, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE));
  if (!service) {
    if (GetLastError() == ERROR_SERVICE_DOES_NOT_EXIST) {
      return absl::OkStatus();
    }
    return LastError("cannot open the service");
  }
  SERVICE_STATUS status{};
  if (ControlService(service.get(), SERVICE_CONTROL_STOP, &status)) {
    // The server stops within its wait hint; give it twice that.
    for (int i = 0; i < 200 && status.dwCurrentState != SERVICE_STOPPED; ++i) {
      Sleep(100);
      if (!QueryServiceStatus(service.get(), &status)) break;
    }
  }
  if (!DeleteService(service.get()) &&
      GetLastError() != ERROR_SERVICE_MARKED_FOR_DELETE) {
    return LastError("cannot delete the service");
  }
  return absl::OkStatus();
}

absl::Status RunService(absl::FunctionRef<absl::Status(std::stop_token)> run) {
  Running state{.run = &run, .stop = {}, .handle = nullptr, .result = {}};
  running = &state;
  wchar_t name[] = L"wsc-server";
  const SERVICE_TABLE_ENTRYW table[] = {{name, ServiceMain},
                                        {nullptr, nullptr}};
  const bool dispatched = StartServiceCtrlDispatcherW(table) != 0;
  const DWORD error = GetLastError();
  running = nullptr;
  if (dispatched) return state.result;
  // Not started by the SCM: a console run.
  if (error == ERROR_FAILED_SERVICE_CONTROLLER_CONNECT) {
    return RunInForeground(run);
  }
  return absl::InternalError(
      absl::StrCat("cannot start as a service: Windows error ", error));
}

}  // namespace wsc_server

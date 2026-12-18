// The Windows service: the service control manager (SCM) starts the server
// through ServiceMain and stops it through the control handler.
// clang-format off: windows.h first.
#include <windows.h>
// clang-format on

#include <array>
#include <stop_token>
#include <string>

#include "absl/functional/function_ref.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "src/platform/foreground.h"
#include "src/platform/service.h"

namespace wsc_server {
namespace {

constexpr const wchar_t* kName = L"wsc-server";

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
    running->result = absl::InternalError(absl::StrCat(
        "cannot register the service handler: Windows error ", GetLastError()));
    return;
  }
  Report(SERVICE_RUNNING);
  running->result = (*running->run)(running->stop.get_token());
  Report(SERVICE_STOPPED, !running->result.ok());
}

}  // namespace

absl::Status RunService(absl::FunctionRef<absl::Status(std::stop_token)> run) {
  Running state{.run = &run, .stop = {}, .handle = nullptr, .result = {}};
  running = &state;
  std::wstring name = kName;
  const std::array<SERVICE_TABLE_ENTRYW, 2> table = {
      {{name.data(), ServiceMain}, {nullptr, nullptr}}};
  const bool dispatched = StartServiceCtrlDispatcherW(table.data()) != 0;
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

void IgnoreBrokenPipes() {}

}  // namespace wsc_server

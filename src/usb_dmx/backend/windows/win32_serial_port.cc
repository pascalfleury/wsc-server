#include "src/usb_dmx/backend/windows/win32_serial_port.h"

// clang-format off: timeapi.h needs windows.h first.
#include <windows.h>
#include <timeapi.h>
// clang-format on

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "src/usb_dmx/hal/serial_port.h"

namespace wsc_server::usb_dmx {
namespace {

absl::Status LastError(std::string_view path) {
  const DWORD error = GetLastError();
  const std::string message = absl::StrCat(
      path, ": ", std::system_category().message(static_cast<int>(error)));
  switch (error) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND:
    case ERROR_DEVICE_NOT_CONNECTED:
    case ERROR_BAD_COMMAND:  // unplugged while open
    case ERROR_OPERATION_ABORTED:
      return absl::NotFoundError(message);
    case ERROR_ACCESS_DENIED:  // another program has the port
    default:
      return absl::UnavailableError(message);
  }
}

DWORD Ms(absl::Duration timeout) {
  return static_cast<DWORD>(
      absl::ToInt64Milliseconds(absl::Ceil(timeout, absl::Milliseconds(1))));
}

class Win32SerialPort final : public SerialPort {
 public:
  // 1 ms timer resolution while a port is open: the Open DMX writer sleeps
  // through break, mark-after-break and the frame clock, and the default
  // 15.6 ms tick would stretch each sleep.
  Win32SerialPort(HANDLE handle, std::string path)
      : handle_(handle), path_(std::move(path)) {
    timeBeginPeriod(1);
  }
  ~Win32SerialPort() override {
    CloseHandle(handle_);
    timeEndPeriod(1);
  }
  Win32SerialPort(const Win32SerialPort&) = delete;
  Win32SerialPort& operator=(const Win32SerialPort&) = delete;

  absl::Status Configure(const SerialSettings& settings) override {
    DCB dcb{};
    dcb.DCBlength = sizeof(dcb);
    if (!GetCommState(handle_, &dcb)) return LastError(path_);
    dcb.BaudRate = settings.baud;
    dcb.ByteSize = settings.data_bits;
    dcb.StopBits = settings.stop_bits == 2 ? TWOSTOPBITS : ONESTOPBIT;
    dcb.Parity = NOPARITY;
    dcb.fBinary = TRUE;
    dcb.fParity = FALSE;
    dcb.fOutxCtsFlow = FALSE;
    dcb.fOutxDsrFlow = FALSE;
    dcb.fDtrControl = DTR_CONTROL_DISABLE;
    dcb.fRtsControl = settings.rts ? RTS_CONTROL_ENABLE : RTS_CONTROL_DISABLE;
    dcb.fOutX = FALSE;
    dcb.fInX = FALSE;
    dcb.fNull = FALSE;
    dcb.fAbortOnError = FALSE;
    if (!SetCommState(handle_, &dcb)) return LastError(path_);
    return absl::OkStatus();
  }

  absl::Status SetBreak(bool on) override {
    if (!(on ? SetCommBreak(handle_) : ClearCommBreak(handle_))) {
      return LastError(path_);
    }
    return absl::OkStatus();
  }

  absl::Status Write(std::span<const uint8_t> bytes,
                     absl::Duration timeout) override {
    COMMTIMEOUTS timeouts{};
    timeouts.WriteTotalTimeoutConstant = Ms(timeout);
    if (!SetCommTimeouts(handle_, &timeouts)) return LastError(path_);
    DWORD written = 0;
    if (!WriteFile(handle_, bytes.data(), static_cast<DWORD>(bytes.size()),
                   &written, nullptr)) {
      return LastError(path_);
    }
    if (written != bytes.size()) {
      return absl::DeadlineExceededError(
          absl::StrCat(path_, ": write timed out"));
    }
    return absl::OkStatus();
  }

  absl::StatusOr<size_t> Read(std::span<uint8_t> into,
                              absl::Duration timeout) override {
    // Returns as soon as a byte arrives, or after `timeout` with none.
    COMMTIMEOUTS timeouts{};
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutMultiplier = MAXDWORD;
    timeouts.ReadTotalTimeoutConstant = Ms(timeout);
    if (!SetCommTimeouts(handle_, &timeouts)) return LastError(path_);
    DWORD read = 0;
    if (!ReadFile(handle_, into.data(), static_cast<DWORD>(into.size()), &read,
                  nullptr)) {
      return LastError(path_);
    }
    return static_cast<size_t>(read);
  }

  absl::Status Purge() override {
    if (!PurgeComm(handle_, PURGE_RXABORT | PURGE_RXCLEAR | PURGE_TXABORT |
                                PURGE_TXCLEAR)) {
      return LastError(path_);
    }
    return absl::OkStatus();
  }

 private:
  HANDLE handle_;
  std::string path_;
};

}  // namespace

absl::StatusOr<std::unique_ptr<SerialPort>> Win32SerialPortOpener::Open(
    std::string_view port_path) {
  std::string path(port_path);
  // No sharing: one driver per port.
  const HANDLE handle =
      CreateFileA(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                  OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE) return LastError(path);
  return std::make_unique<Win32SerialPort>(handle, std::move(path));
}

}  // namespace wsc_server::usb_dmx

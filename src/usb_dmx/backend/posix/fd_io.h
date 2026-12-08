#ifndef WSC_SERVER_SRC_USB_DMX_BACKEND_POSIX_FD_IO_H_
#define WSC_SERVER_SRC_USB_DMX_BACKEND_POSIX_FD_IO_H_

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"

// What the Linux and macOS serial ports share: errno mapping and
// non-blocking I/O with poll() timeouts on an O_NONBLOCK file descriptor.
namespace wsc_server::usb_dmx::posix {

// PermissionDenied, NotFound (device gone) or Unavailable.
absl::Status Errno(std::string_view what, int error);

absl::Status WriteAll(int fd, std::string_view path,
                      std::span<const uint8_t> bytes, absl::Duration timeout);

// Up to into.size() bytes; 0 when none came within `timeout`.
absl::StatusOr<size_t> ReadSome(int fd, std::string_view path,
                                std::span<uint8_t> into,
                                absl::Duration timeout);

}  // namespace wsc_server::usb_dmx::posix

#endif  // WSC_SERVER_SRC_USB_DMX_BACKEND_POSIX_FD_IO_H_

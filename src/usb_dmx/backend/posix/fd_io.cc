#include "src/usb_dmx/backend/posix/fd_io.h"

#include <poll.h>
#include <unistd.h>

#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <system_error>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"

namespace wsc_server::usb_dmx::posix {
namespace {

int PollMs(absl::Duration timeout) {
  return static_cast<int>(
      absl::ToInt64Milliseconds(absl::Ceil(timeout, absl::Milliseconds(1))));
}

}  // namespace

absl::Status Errno(std::string_view what, int error) {
  const std::string message =
      absl::StrCat(what, ": ", std::generic_category().message(error));
  switch (error) {
    case EACCES:
    case EPERM:
      return absl::PermissionDeniedError(message);
    case ENOENT:
    case ENODEV:
    case ENXIO:
      return absl::NotFoundError(message);
    default:
      return absl::UnavailableError(message);
  }
}

absl::Status WriteAll(int fd, std::string_view path,
                      std::span<const uint8_t> bytes, absl::Duration timeout) {
  using std::chrono::steady_clock;  // the wall clock may be set meanwhile
  const steady_clock::time_point start = steady_clock::now();
  while (!bytes.empty()) {
    const ssize_t n = ::write(fd, bytes.data(), bytes.size());
    if (n > 0) {
      bytes = bytes.subspan(static_cast<size_t>(n));
      continue;
    }
    if (n < 0 && errno != EAGAIN && errno != EINTR) return Errno(path, errno);
    const absl::Duration left =
        timeout - absl::FromChrono(steady_clock::now() - start);
    if (left <= absl::ZeroDuration()) {
      return absl::DeadlineExceededError(
          absl::StrCat(path, ": write timed out"));
    }
    pollfd pfd{.fd = fd, .events = POLLOUT, .revents = 0};
    if (::poll(&pfd, 1, PollMs(left)) < 0 && errno != EINTR) {
      return Errno(path, errno);
    }
  }
  return absl::OkStatus();
}

absl::StatusOr<size_t> ReadSome(int fd, std::string_view path,
                                std::span<uint8_t> into,
                                absl::Duration timeout) {
  pollfd pfd{.fd = fd, .events = POLLIN, .revents = 0};
  const int ready = ::poll(&pfd, 1, PollMs(timeout));
  if (ready < 0) {
    if (errno == EINTR) return 0;
    return Errno(path, errno);
  }
  if (ready == 0) return 0;
  if ((pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 &&
      (pfd.revents & POLLIN) == 0) {
    return absl::NotFoundError(absl::StrCat(path, ": device gone"));
  }
  const ssize_t n = ::read(fd, into.data(), into.size());
  if (n < 0) {
    if (errno == EAGAIN) return 0;
    return Errno(path, errno);
  }
  return static_cast<size_t>(n);
}

}  // namespace wsc_server::usb_dmx::posix

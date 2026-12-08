#include "src/usb_dmx/backend/linux/termios2_serial_port.h"

// termios2 comes from the kernel headers; <termios.h> would clash with them.
#include <asm/termbits.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "src/usb_dmx/backend/posix/fd_io.h"
#include "src/usb_dmx/hal/serial_port.h"

namespace wsc_server::usb_dmx {
namespace {

using posix::Errno;

class Termios2SerialPort final : public SerialPort {
 public:
  Termios2SerialPort(int fd, std::string path)
      : fd_(fd), path_(std::move(path)) {}
  ~Termios2SerialPort() override { ::close(fd_); }
  Termios2SerialPort(const Termios2SerialPort&) = delete;
  Termios2SerialPort& operator=(const Termios2SerialPort&) = delete;

  absl::Status Configure(const SerialSettings& settings) override {
    termios2 tio{};
    if (::ioctl(fd_, TCGETS2, &tio) != 0) return Errno(path_, errno);
    // Raw mode, as cfmakeraw() does.
    tio.c_iflag &= ~(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL |
                     IXON | IXOFF | IXANY);
    tio.c_oflag &= ~OPOST;
    tio.c_lflag &= ~(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    tio.c_cflag &= ~(CSIZE | PARENB | CSTOPB | CRTSCTS | CBAUD);
    tio.c_cflag |= CLOCAL | CREAD | BOTHER;
    tio.c_cflag |= settings.data_bits == 7 ? CS7 : CS8;
    if (settings.stop_bits == 2) tio.c_cflag |= CSTOPB;
    tio.c_ispeed = settings.baud;
    tio.c_ospeed = settings.baud;
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    if (::ioctl(fd_, TCSETS2, &tio) != 0) return Errno(path_, errno);
    const int rts = TIOCM_RTS;
    // Not every tty has modem lines (a pty does not): RTS is best effort.
    (void)::ioctl(fd_, settings.rts ? TIOCMBIS : TIOCMBIC, &rts);
    return absl::OkStatus();
  }

  absl::Status SetBreak(bool on) override {
    if (::ioctl(fd_, on ? TIOCSBRK : TIOCCBRK) != 0) return Errno(path_, errno);
    return absl::OkStatus();
  }

  absl::Status Write(std::span<const uint8_t> bytes,
                     absl::Duration timeout) override {
    return posix::WriteAll(fd_, path_, bytes, timeout);
  }

  absl::StatusOr<size_t> Read(std::span<uint8_t> into,
                              absl::Duration timeout) override {
    return posix::ReadSome(fd_, path_, into, timeout);
  }

  absl::Status Purge() override {
    if (::ioctl(fd_, TCFLSH, TCIOFLUSH) != 0) return Errno(path_, errno);
    return absl::OkStatus();
  }

 private:
  int fd_;
  std::string path_;
};

}  // namespace

absl::StatusOr<std::unique_ptr<SerialPort>> Termios2SerialPortOpener::Open(
    std::string_view port_path) {
  std::string path(port_path);
  const int fd =
      ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) {
    if (errno == EACCES) {
      return absl::PermissionDeniedError(
          absl::StrCat(path,
                       ": permission denied; add the user to group dialout or "
                       "install packaging/udev/60-wsc-server-usb-dmx.rules"));
    }
    return Errno(path, errno);
  }
  // One driver per port: other processes get EBUSY.
  if (::ioctl(fd, TIOCEXCL) != 0) {
    const int error = errno;
    ::close(fd);
    return Errno(path, error);
  }
  return std::make_unique<Termios2SerialPort>(fd, std::move(path));
}

}  // namespace wsc_server::usb_dmx

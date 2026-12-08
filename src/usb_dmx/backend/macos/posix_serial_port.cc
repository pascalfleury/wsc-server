#include "src/usb_dmx/backend/macos/posix_serial_port.h"

#include <IOKit/serial/ioss.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "src/usb_dmx/backend/posix/fd_io.h"
#include "src/usb_dmx/hal/serial_port.h"

namespace wsc_server::usb_dmx {
namespace {

using posix::Errno;

class PosixSerialPort final : public SerialPort {
 public:
  PosixSerialPort(int fd, std::string path) : fd_(fd), path_(std::move(path)) {}
  ~PosixSerialPort() override { ::close(fd_); }
  PosixSerialPort(const PosixSerialPort&) = delete;
  PosixSerialPort& operator=(const PosixSerialPort&) = delete;

  absl::Status Configure(const SerialSettings& settings) override {
    termios tio{};
    if (::tcgetattr(fd_, &tio) != 0) return Errno(path_, errno);
    ::cfmakeraw(&tio);
    tio.c_cflag &= ~(CSIZE | PARENB | CSTOPB | CRTSCTS);
    tio.c_cflag |= CLOCAL | CREAD;
    tio.c_cflag |= settings.data_bits == 7 ? CS7 : CS8;
    if (settings.stop_bits == 2) tio.c_cflag |= CSTOPB;
    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;
    if (::tcsetattr(fd_, TCSANOW, &tio) != 0) return Errno(path_, errno);
    // After tcsetattr(), which would reset it to a standard rate.
    speed_t speed = settings.baud;
    if (::ioctl(fd_, IOSSIOSPEED, &speed) != 0) return Errno(path_, errno);
    const int rts = TIOCM_RTS;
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
    if (::tcflush(fd_, TCIOFLUSH) != 0) return Errno(path_, errno);
    return absl::OkStatus();
  }

 private:
  int fd_;
  std::string path_;
};

}  // namespace

absl::StatusOr<std::unique_ptr<SerialPort>> PosixSerialPortOpener::Open(
    std::string_view port_path) {
  std::string path(port_path);
  const int fd =
      ::open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
  if (fd < 0) return Errno(path, errno);
  // One driver per port: other processes get EBUSY.
  if (::ioctl(fd, TIOCEXCL) != 0) {
    const int error = errno;
    ::close(fd);
    return Errno(path, error);
  }
  return std::make_unique<PosixSerialPort>(fd, std::move(path));
}

}  // namespace wsc_server::usb_dmx

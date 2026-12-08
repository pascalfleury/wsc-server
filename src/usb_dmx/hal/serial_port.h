#ifndef WSC_SERVER_SRC_USB_DMX_HAL_SERIAL_PORT_H_
#define WSC_SERVER_SRC_USB_DMX_HAL_SERIAL_PORT_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"

namespace wsc_server::usb_dmx {

struct SerialSettings {
  uint32_t baud = 250'000;
  uint8_t data_bits = 8;
  uint8_t stop_bits = 2;  // DMX512: 8N2
  bool rts = false;       // Pro widgets want RTS cleared (as QLC+ does)
};

// An open serial port. Blocking calls with timeouts; used by one thread at a
// time.
class SerialPort {
 public:
  virtual ~SerialPort() = default;
  virtual absl::Status Configure(const SerialSettings& settings) = 0;
  virtual absl::Status SetBreak(bool on) = 0;
  // Returns once the OS driver has taken all the bytes, which is before they
  // are on the wire.
  virtual absl::Status Write(std::span<const uint8_t> bytes,
                             absl::Duration timeout) = 0;
  // What arrived within `timeout`; 0 bytes when nothing did.
  virtual absl::StatusOr<size_t> Read(std::span<uint8_t> into,
                                      absl::Duration timeout) = 0;
  virtual absl::Status Purge() = 0;  // drops pending input and output
};

class SerialPortOpener {
 public:
  virtual ~SerialPortOpener() = default;
  // PermissionDenied when the OS refuses access (Linux: not in group
  // dialout); NotFound when the port is gone.
  virtual absl::StatusOr<std::unique_ptr<SerialPort>> Open(
      std::string_view port_path) = 0;
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_HAL_SERIAL_PORT_H_

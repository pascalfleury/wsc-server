#ifndef WSC_SERVER_SRC_USB_DMX_PORT_DRIVER_H_
#define WSC_SERVER_SRC_USB_DMX_PORT_DRIVER_H_

#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <stop_token>
#include <thread>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "src/usb_dmx/hal/serial_port.h"
#include "src/usb_dmx/probe.h"

namespace wsc_server::usb_dmx {

// One open device: a thread that owns its serial port and writes the latest
// frame of each DMX output. Widgets with a microcontroller (Pro family) get a
// message per new frame and repeat it themselves; Open DMX gets break,
// mark-after-break and the frame, over and over (USB_DMX.org, Runtime).
// Send() is thread-safe; the constructor and destructor run on the owner's
// strand.
class PortDriver {
 public:
  // `on_error` runs on the driver's thread, once, when a write fails; the
  // driver then stops writing.
  PortDriver(DeviceShape shape, std::unique_ptr<SerialPort> port,
             absl::AnyInvocable<void(absl::Status)> on_error);
  ~PortDriver();  // stops and joins the thread
  PortDriver(const PortDriver&) = delete;
  PortDriver& operator=(const PortDriver&) = delete;

  // The next frame of output `output` (an index into DeviceShape::outputs):
  // slots 1..n, no START code. Returns at once.
  void Send(size_t output, std::span<const uint8_t> slots);
  // Stops writing `output` until the next Send() (Open DMX only: a widget
  // with a microcontroller keeps its last frame).
  void Release(size_t output);

 private:
  struct Mailbox {
    std::array<uint8_t, 512> slots{};
    size_t size = 0;
    uint64_t sequence = 0;  // 0: nothing sent yet
    bool released = false;
  };

  void Run(std::stop_token stop);
  void RunWidget(std::stop_token stop);
  void RunOpenDmx(std::stop_token stop);

  const DeviceShape shape_;
  std::unique_ptr<SerialPort> port_;  // used by the thread only
  absl::AnyInvocable<void(absl::Status)> on_error_;

  std::mutex mu_;
  std::condition_variable_any changed_;
  std::vector<Mailbox> mailboxes_;  // guarded by mu_, one per output

  std::jthread thread_;  // last: starts after everything above exists
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_PORT_DRIVER_H_

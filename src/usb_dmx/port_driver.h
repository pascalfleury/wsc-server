#ifndef WSC_SERVER_SRC_USB_DMX_PORT_DRIVER_H_
#define WSC_SERVER_SRC_USB_DMX_PORT_DRIVER_H_

#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stop_token>
#include <thread>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "src/usb_dmx/hal/serial_port.h"
#include "src/usb_dmx/probe.h"
#include "src/usb_dmx/widget_rdm.h"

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
  // driver then stops writing. With `rdm`, a widget that does RDM looks for
  // devices on its outputs all the time.
  PortDriver(DeviceShape shape, std::unique_ptr<SerialPort> port,
             absl::AnyInvocable<void(absl::Status)> on_error,
             std::optional<RdmHooks> rdm = std::nullopt);
  ~PortDriver();  // stops and joins the thread
  PortDriver(const PortDriver&) = delete;
  PortDriver& operator=(const PortDriver&) = delete;

  // The next frame of output `output` (an index into DeviceShape::outputs):
  // slots 1..n, no START code. Returns at once.
  void Send(size_t output, std::span<const uint8_t> slots);
  // Stops writing `output` until the next Send() (Open DMX only: a widget
  // with a microcontroller keeps its last frame).
  void Release(size_t output);
  // Sends a GET or SET, without its start code, to a device on `output`;
  // RdmHooks::on_message gets the answer. Returns at once. Dropped when the
  // widget does no RDM or too many wait.
  void SendRdm(size_t output, std::vector<uint8_t> message);

 private:
  struct RdmRequest {
    size_t output;
    std::vector<uint8_t> message;
  };
  struct Mailbox {
    std::array<uint8_t, 512> slots{};
    size_t size = 0;
    uint64_t sequence = 0;  // 0: nothing sent yet
    bool released = false;
  };

  void Run(std::stop_token stop);
  void RunWidget(std::stop_token stop);
  // Writes the frames that are new since `written`.
  absl::Status WriteFrames(std::span<const Mailbox> mailboxes,
                           std::vector<uint64_t>& written);
  void RunOpenDmx(std::stop_token stop);

  const DeviceShape shape_;
  std::unique_ptr<SerialPort> port_;  // used by the thread only
  absl::AnyInvocable<void(absl::Status)> on_error_;
  std::optional<RdmHooks> rdm_hooks_;  // used by the thread only

  std::mutex mu_;
  std::condition_variable_any changed_;
  std::vector<Mailbox> mailboxes_;       // guarded by mu_, one per output
  std::deque<RdmRequest> rdm_requests_;  // guarded by mu_

  std::jthread thread_;  // last: starts after everything above exists
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_PORT_DRIVER_H_

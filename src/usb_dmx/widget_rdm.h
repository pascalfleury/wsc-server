#ifndef WSC_SERVER_SRC_USB_DMX_WIDGET_RDM_H_
#define WSC_SERVER_SRC_USB_DMX_WIDGET_RDM_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "src/rdm/discovery.h"
#include "src/rdm/rdm.h"
#include "src/usb_dmx/codec/enttec_pro.h"
#include "src/usb_dmx/hal/serial_port.h"
#include "src/usb_dmx/probe.h"

namespace wsc_server::usb_dmx {

// Who wants RDM on a device's outputs. The callbacks run on its driver's
// thread.
struct RdmHooks {
  rdm::Uid controller;  // what the server sends as
  // The answer of a device to a GET or SET, without the start code.
  absl::AnyInvocable<void(size_t output, std::vector<uint8_t> message)>
      on_message;
  // All the devices of the output, whenever they were checked.
  absl::AnyInvocable<void(size_t output, std::vector<rdm::Uid> devices)>
      on_devices;
};

// RDM on the outputs of a widget with Pro framing (USB_DMX.org, "RDM"): finds
// the devices and carries requests to them. Each call does one exchange with
// the widget, which stops its DMX output until it gets the next frame. The
// driver's thread calls it.
class WidgetRdm {
 public:
  using Clock = std::chrono::steady_clock;

  // How long a widget may take to answer. shortcut: a guess from the 16 ms
  // that FTDI chips hold bytes back and the waits of OLA and QLC+; measure it
  // with each widget, since DMX pauses as long on every silent question.
  static constexpr std::chrono::milliseconds kAnswerTimeout{100};
  // Between two questions to a line where nothing happens.
  static constexpr std::chrono::seconds kCheckInterval{2};

  WidgetRdm(SerialPort& port, const DeviceShape& shape, RdmHooks& hooks);

  // Whether this widget does RDM: asks for its firmware version.
  bool Supported();

  // When Discover() is due.
  [[nodiscard]] Clock::time_point due() const;
  // The next question of the search on the output that is due first.
  absl::Status Discover();
  // Sends a GET or SET and waits for its answer.
  absl::Status Request(size_t output, std::span<const uint8_t> message);

 private:
  struct Line {
    rdm::Discovery discovery;
    Clock::time_point due;           // the next question
    Clock::time_point search_start;  // of the search it belongs to
    bool search_found = false;       // a new device
  };

  // Sends the message and returns what the line answered: all the bytes for a
  // kBranch, the message without its start code for a kMute, and nothing for
  // the rest. Reports the answers to GETs and SETs, also late ones.
  absl::StatusOr<std::vector<uint8_t>> Exchange(size_t output,
                                                rdm::Discovery::Kind kind,
                                                std::span<const uint8_t> data);

  SerialPort& port_;
  const DeviceShape& shape_;
  RdmHooks& hooks_;
  pro::ProReader reader_;
  // Older firmware ends each search question with a timeout message, also
  // after an answer, and is confused by a request before that.
  bool timeout_after_branch_ = true;
  std::vector<Line> lines_;  // one per output
};

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_WIDGET_RDM_H_

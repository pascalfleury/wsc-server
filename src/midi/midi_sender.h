#ifndef WSC_SERVER_SRC_MIDI_MIDI_SENDER_H_
#define WSC_SERVER_SRC_MIDI_MIDI_SENDER_H_

#include <cstdint>
#include <span>

#include "absl/status/status.h"

namespace wsc_server {

// The MIDI output ports by the numbers the configuration gives them, which
// are the consoles' port_index. An interface so that the MIDI output can be
// tested without devices.
class MidiSender {
 public:
  virtual ~MidiSender() = default;
  // Whether the number has a port, plugged or not.
  [[nodiscard]] virtual bool Has(uint8_t port) const = 0;
  // NO_ROUTE (libwsc/error.h) when the number has no port, or its port is
  // unplugged.
  [[nodiscard]] virtual absl::Status Check(uint8_t port) const = 0;
  // Sends one complete message.
  virtual absl::Status Send(uint8_t port, std::span<const uint8_t> message) = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_MIDI_MIDI_SENDER_H_

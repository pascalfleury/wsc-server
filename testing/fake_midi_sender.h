#ifndef WSC_SERVER_TESTING_FAKE_MIDI_SENDER_H_
#define WSC_SERVER_TESTING_FAKE_MIDI_SENDER_H_

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "libwsc/error.h"
#include "src/midi/midi_sender.h"

namespace wsc_server {

// Records every message instead of sending it. Ports 0 to 9 exist.
class FakeMidiSender final : public MidiSender {
 public:
  using Sent = std::pair<uint8_t, std::vector<uint8_t>>;

  [[nodiscard]] bool Has(uint8_t port) const override { return port < 10; }
  [[nodiscard]] absl::Status Check(uint8_t port) const override {
    if (!Has(port)) return wsc::Error(wsc::ErrorCode::kNoRoute, "no such port");
    if (unplugged) return wsc::Error(wsc::ErrorCode::kNoRoute, "unplugged");
    return absl::OkStatus();
  }
  absl::Status Send(uint8_t port, std::span<const uint8_t> message) override {
    sent.emplace_back(port,
                      std::vector<uint8_t>(message.begin(), message.end()));
    return absl::OkStatus();
  }

  bool unplugged = false;  // every port
  std::vector<Sent> sent;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_TESTING_FAKE_MIDI_SENDER_H_

// libFuzzer target for midi::Decode and DecodeIdentity, which parse what MIDI
// devices send. Property: no crash, and an MSC cue that was read can be sent
// again.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>
#include <variant>

#include "src/midi/midi.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  namespace midi = wsc_server::midi;
  if (const auto identity = midi::DecodeIdentity(std::span(data, size));
      identity && identity->manufacturer.empty()) {
    std::abort();
  }
  const std::optional<midi::Event> event = midi::Decode(std::span(data, size));
  if (!event) return 0;
  if (const auto* msc = std::get_if<midi::ShowControlEvent>(&*event)) {
    if (midi::Decode(midi::ShowControl(msc->device_id, msc->format,
                                       msc->command, msc->cue, msc->list)) !=
        event) {
      std::abort();
    }
  }
  return 0;
}

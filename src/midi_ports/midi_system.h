#ifndef WSC_SERVER_SRC_MIDI_PORTS_MIDI_SYSTEM_H_
#define WSC_SERVER_SRC_MIDI_PORTS_MIDI_SYSTEM_H_

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace wsc_server {

// A MIDI output port of the operating system.
struct MidiPortInfo {
  // Differs for each time the port was plugged in, where the OS tells.
  uint64_t handle = 0;
  std::string name;
  // Where the device is plugged in; empty when the OS does not say.
  std::string location;

  friend bool operator==(const MidiPortInfo&, const MidiPortInfo&) = default;
};

class MidiOutput {
 public:
  virtual ~MidiOutput() = default;
  virtual absl::Status Send(std::span<const uint8_t> message) = 0;
};

// The operating system's MIDI outputs. An interface so that MidiPorts can be
// tested without devices. Use it, and destroy it, on the thread that made
// it: CoreMIDI reports changes only there. Its outputs may be used on any.
class MidiSystem {
 public:
  virtual ~MidiSystem() = default;
  // The ports there are now.
  virtual std::vector<MidiPortInfo> Outputs() = 0;
  // Opens a port that Outputs() last returned.
  virtual absl::StatusOr<std::unique_ptr<MidiOutput>> Open(
      const MidiPortInfo& port) = 0;
};

// ALSA, CoreMIDI or WinMM, through libremidi (D-43). Fails when the computer
// has no MIDI, e.g. no ALSA library.
absl::StatusOr<std::unique_ptr<MidiSystem>> MakeMidiSystem();

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_MIDI_PORTS_MIDI_SYSTEM_H_

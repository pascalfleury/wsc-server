#ifndef WSC_SERVER_SRC_MIDI_PORTS_MIDI_SYSTEM_H_
#define WSC_SERVER_SRC_MIDI_PORTS_MIDI_SYSTEM_H_

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"

namespace wsc_server {

// A MIDI port of the operating system.
struct MidiPortInfo {
  // Differs for each time the port was plugged in, where the OS tells.
  uint64_t handle = 0;
  std::string name;
  // Where the device is plugged in; empty when the OS does not say.
  std::string location;

  friend bool operator==(const MidiPortInfo&, const MidiPortInfo&) = default;
};

// Thread-safe.
class MidiOutput {
 public:
  virtual ~MidiOutput() = default;
  virtual absl::Status Send(std::span<const uint8_t> message) = 0;
};

// An open MIDI input; closed when destroyed, which waits for its callback.
class MidiInput {
 public:
  // Called with each complete message, on a thread of the library.
  using OnMessage = absl::AnyInvocable<void(std::span<const uint8_t>)>;

  virtual ~MidiInput() = default;
};

// The operating system's MIDI ports. An interface so that MidiPorts can be
// tested without devices. Use it, and destroy it, on the thread that made
// it: CoreMIDI reports changes only there. Its outputs may be used on any. The
// ports that this server opens itself are not listed.
class MidiSystem {
 public:
  virtual ~MidiSystem() = default;
  // The ports there are now.
  virtual std::vector<MidiPortInfo> Outputs() = 0;
  virtual std::vector<MidiPortInfo> Inputs() = 0;
  // Open a port that Outputs() or Inputs() last returned.
  virtual absl::StatusOr<std::unique_ptr<MidiOutput>> OpenOutput(
      const MidiPortInfo& port) = 0;
  virtual absl::StatusOr<std::unique_ptr<MidiInput>> OpenInput(
      const MidiPortInfo& port, MidiInput::OnMessage on_message) = 0;
};

// ALSA, CoreMIDI or WinMM, through libremidi (D-43). Fails when the computer
// has no MIDI, e.g. no ALSA library.
absl::StatusOr<std::unique_ptr<MidiSystem>> MakeMidiSystem();

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_MIDI_PORTS_MIDI_SYSTEM_H_

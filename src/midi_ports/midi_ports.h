#ifndef WSC_SERVER_SRC_MIDI_PORTS_MIDI_PORTS_H_
#define WSC_SERVER_SRC_MIDI_PORTS_MIDI_PORTS_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "src/midi/midi_sender.h"
#include "src/midi_ports/midi_system.h"

namespace wsc_server {

// The MIDI output ports by number. Once a second it opens the configured
// ports that were plugged in and drops those that are gone, so a port keeps
// its number while its device is away. Thread-safe.
class MidiPorts final : public MidiSender {
 public:
  // Port names by number: a port's name, or "name@location" for one of
  // several devices with the same name.
  using Names = std::map<uint8_t, std::string>;
  using MakeSystem =
      absl::AnyInvocable<absl::StatusOr<std::unique_ptr<MidiSystem>>()>;

  explicit MidiPorts(Names names);

  // Calls Scan() once a second on a thread of its own, with the system that
  // `make_system` makes there.
  void Start(MakeSystem make_system);

  // Looks for the ports that came and went.
  void Scan(MidiSystem& system) ABSL_LOCKS_EXCLUDED(mutex_);

  [[nodiscard]] absl::Status Check(uint8_t port) const override
      ABSL_LOCKS_EXCLUDED(mutex_);
  absl::Status Send(uint8_t port, std::span<const uint8_t> message) override
      ABSL_LOCKS_EXCLUDED(mutex_);

  // A port of the operating system.
  struct Device {
    std::string id;  // "name@location", or the name without a location
    std::string name;
    std::vector<uint8_t> ports;  // the numbers it is open as
  };
  [[nodiscard]] std::vector<Device> Devices() const ABSL_LOCKS_EXCLUDED(mutex_);
  // The configured ports: name, and whether it is plugged in.
  struct Port {
    std::string name;
    bool online;
  };
  [[nodiscard]] std::map<uint8_t, Port> Ports() const
      ABSL_LOCKS_EXCLUDED(mutex_);

 private:
  struct Slot {
    std::string name;
    uint64_t handle = 0;
    std::shared_ptr<MidiOutput> output;  // null: unplugged
  };

  mutable absl::Mutex mutex_;
  std::map<uint8_t, Slot> slots_ ABSL_GUARDED_BY(mutex_);
  std::vector<MidiPortInfo> seen_ ABSL_GUARDED_BY(mutex_);
  std::jthread thread_;  // last: it uses the members above
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_MIDI_PORTS_MIDI_PORTS_H_

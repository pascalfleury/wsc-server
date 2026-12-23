#ifndef WSC_SERVER_SRC_MIDI_PORTS_MIDI_PORTS_H_
#define WSC_SERVER_SRC_MIDI_PORTS_MIDI_PORTS_H_

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "src/midi/midi.h"
#include "src/midi/midi_sender.h"
#include "src/midi_ports/midi_system.h"

namespace wsc_server {

// The MIDI output and input ports by number. Once a second it opens the
// configured ports that were plugged in and drops those that are gone, so a
// port keeps its number while its device is away. Thread-safe.
class MidiPorts final : public MidiSender {
 public:
  // Port names by number: a port's name, or "name@location" for one of
  // several devices with the same name.
  using Names = std::map<uint8_t, std::string>;
  using MakeSystem =
      absl::AnyInvocable<absl::StatusOr<std::unique_ptr<MidiSystem>>()>;

  // Gets each complete message from an input port, by the port's number, on a
  // thread of the MIDI library.
  using OnMessage =
      absl::AnyInvocable<void(uint8_t port, std::span<const uint8_t>) const>;

  // With `identify`, a device that is open as an output and as an input is
  // asked who it is, each time it is plugged in.
  explicit MidiPorts(Names outputs, Names inputs = {},
                     OnMessage on_message = nullptr, bool identify = false);

  // Calls Scan(), and then `after_scan`, once a second on a thread of its own,
  // with the system that `make_system` makes there; while it fails, it is
  // asked again every `retry`.
  void Start(MakeSystem make_system,
             absl::AnyInvocable<void()> after_scan = nullptr,
             absl::Duration retry = absl::Seconds(10));

  // Looks for the ports that came and went.
  void Scan(MidiSystem& system) ABSL_LOCKS_EXCLUDED(mutex_);

  [[nodiscard]] bool Has(uint8_t port) const override
      ABSL_LOCKS_EXCLUDED(mutex_);
  [[nodiscard]] absl::Status Check(uint8_t port) const override
      ABSL_LOCKS_EXCLUDED(mutex_);
  absl::Status Send(uint8_t port, std::span<const uint8_t> message) override
      ABSL_LOCKS_EXCLUDED(mutex_);

  // A port of the operating system.
  struct Device {
    std::string id;  // "name@location", or the name without a location
    std::string name;
    std::vector<uint8_t> ports;  // the numbers it is open as
    std::optional<midi::Identity> identity = std::nullopt;  // its answer
  };
  // The configured ports: name, and whether it is plugged in.
  struct Port {
    std::string name;
    bool online;
  };
  // What there is in one direction.
  struct Table {
    std::vector<Device> devices;
    std::map<uint8_t, Port> ports;
  };
  [[nodiscard]] Table Outputs() const ABSL_LOCKS_EXCLUDED(mutex_);
  [[nodiscard]] Table Inputs() const ABSL_LOCKS_EXCLUDED(mutex_);

 private:
  // A configured port; `Open` is a MidiOutput or a MidiInput.
  template <typename Open>
  struct Slot {
    std::string name;
    uint64_t handle = 0;
    std::string id = {};         // of the device, while it is open
    std::shared_ptr<Open> open;  // null: unplugged
  };
  template <typename Open>
  struct Side {
    std::map<uint8_t, Slot<Open>> slots;
    std::vector<MidiPortInfo> seen;
  };

  // Scans one direction: `ports` are there now, `open` opens one.
  template <typename Open>
  void ScanSide(Side<Open>& side, std::string_view what,
                const std::vector<MidiPortInfo>& ports, auto open)
      ABSL_LOCKS_EXCLUDED(mutex_);
  template <typename Open>
  Table MakeTable(const Side<Open>& side) const
      ABSL_SHARED_LOCKS_REQUIRED(mutex_);
  // Asks the devices that can answer and were not asked yet.
  void Identify() ABSL_LOCKS_EXCLUDED(mutex_);
  void OnInput(uint8_t port, std::span<const uint8_t> message)
      ABSL_LOCKS_EXCLUDED(mutex_);

  // A device that was asked who it is, through these handles.
  struct Asked {
    uint64_t output;
    uint64_t input;
    std::optional<midi::Identity> answer = std::nullopt;
  };

  const OnMessage on_message_;
  const bool identify_;
  mutable absl::Mutex mutex_;
  Side<MidiOutput> outputs_ ABSL_GUARDED_BY(mutex_);
  Side<MidiInput> inputs_ ABSL_GUARDED_BY(mutex_);
  std::map<std::string, Asked> asked_ ABSL_GUARDED_BY(mutex_);  // by device ID
  std::jthread thread_;  // last: it uses the members above
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_MIDI_PORTS_MIDI_PORTS_H_

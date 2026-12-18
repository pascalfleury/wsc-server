#include "src/midi_ports/midi_ports.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc/error.h"
#include "src/midi_ports/midi_system.h"

namespace wsc_server {
namespace {

constexpr absl::Duration kScanInterval = absl::Seconds(1);

std::string Id(const MidiPortInfo& port) {
  return port.location.empty() ? port.name
                               : absl::StrCat(port.name, "@", port.location);
}

// The port a configured name means; null when it is not there. Of several
// with the same name, the first.
const MidiPortInfo* Find(const std::vector<MidiPortInfo>& ports,
                         const std::string& name) {
  const auto it = std::ranges::find_if(ports, [&name](const MidiPortInfo& p) {
    return p.name == name || Id(p) == name;
  });
  return it == ports.end() ? nullptr : &*it;
}

}  // namespace

MidiPorts::MidiPorts(Names outputs, Names inputs, OnMessage on_message)
    : on_message_(std::move(on_message)) {
  const absl::MutexLock lock(mutex_);
  for (auto& [number, name] : outputs) {
    outputs_.slots[number].name = std::move(name);
  }
  for (auto& [number, name] : inputs) {
    inputs_.slots[number].name = std::move(name);
  }
}

void MidiPorts::Start(MakeSystem make_system) {
  thread_ = std::jthread([this, make_system = std::move(make_system)](
                             const std::stop_token& stop) mutable {
    const absl::StatusOr<std::unique_ptr<MidiSystem>> system = make_system();
    if (!system.ok()) {
      LOG(WARNING) << "no MIDI: " << system.status();
      return;
    }
    absl::Mutex mutex;
    const std::stop_callback wake(stop, [&mutex] {
      // Makes the wait below look at `stop` again.
      const absl::MutexLock lock(mutex);
    });
    while (!stop.stop_requested()) {
      Scan(**system);
      const auto stopped = [&stop] { return stop.stop_requested(); };
      const absl::MutexLock lock(mutex);
      mutex.AwaitWithTimeout(absl::Condition(&stopped), kScanInterval);
    }
    // The ports close before their system goes, on its thread.
    const absl::MutexLock lock(mutex_);
    for (auto& [number, slot] : outputs_.slots) slot.open = nullptr;
    for (auto& [number, slot] : inputs_.slots) slot.open = nullptr;
  });
}

void MidiPorts::Scan(MidiSystem& system) {
  ScanSide(outputs_, "output", system.Outputs(),
           [&system](uint8_t /*number*/, const MidiPortInfo& port) {
             return system.OpenOutput(port);
           });
  ScanSide(inputs_, "input", system.Inputs(),
           [this, &system](uint8_t number, const MidiPortInfo& port) {
             return system.OpenInput(
                 port, [this, number](std::span<const uint8_t> message) {
                   on_message_(number, message);
                 });
           });
}

template <typename Open>
void MidiPorts::ScanSide(Side<Open>& side, std::string_view what,
                         const std::vector<MidiPortInfo>& ports, auto open) {
  // Only this thread changes the slots' handles; opening may take a while,
  // so not under the lock, which Send() needs.
  std::map<uint8_t, Slot<Open>> slots;
  std::vector<std::shared_ptr<Open>> gone;  // closed after the lock
  {
    const absl::MutexLock lock(mutex_);
    side.seen = ports;
    for (auto& [number, slot] : side.slots) {
      const MidiPortInfo* port = Find(ports, slot.name);
      if (slot.open != nullptr &&
          (port == nullptr || port->handle != slot.handle)) {
        LOG(INFO) << "MIDI " << what << " " << static_cast<int>(number) << " \""
                  << slot.name << "\" is unplugged";
        gone.push_back(std::exchange(slot.open, nullptr));
      }
    }
    slots = side.slots;
  }
  gone.clear();
  for (auto& [number, slot] : slots) {
    const MidiPortInfo* port = Find(ports, slot.name);
    if (port == nullptr || slot.open != nullptr) continue;
    auto opened = open(number, *port);
    if (!opened.ok()) {
      LOG_EVERY_N_SEC(WARNING, 60)
          << "MIDI " << what << " " << static_cast<int>(number) << " \""
          << slot.name << "\" does not open: " << opened.status();
      continue;
    }
    LOG(INFO) << "MIDI " << what << " " << static_cast<int>(number) << " is \""
              << Id(*port) << "\"";
    const absl::MutexLock lock(mutex_);
    Slot<Open>& configured = side.slots[number];
    configured.handle = port->handle;
    configured.open = *std::move(opened);
  }
}

bool MidiPorts::Has(uint8_t port) const {
  const absl::MutexLock lock(mutex_);
  return outputs_.slots.contains(port);
}

absl::Status MidiPorts::Check(uint8_t port) const {
  const absl::MutexLock lock(mutex_);
  const auto it = outputs_.slots.find(port);
  if (it == outputs_.slots.end()) {
    return wsc::Error(wsc::ErrorCode::kNoRoute,
                      absl::StrCat("no MIDI port has the number ", port,
                                   " in /outputs/midi/ports"));
  }
  if (it->second.open == nullptr) {
    return wsc::Error(wsc::ErrorCode::kNoRoute,
                      absl::StrCat("MIDI port ", port, " \"", it->second.name,
                                   "\" is unplugged"));
  }
  return absl::OkStatus();
}

absl::Status MidiPorts::Send(uint8_t port, std::span<const uint8_t> message) {
  if (absl::Status status = Check(port); !status.ok()) return status;
  std::shared_ptr<MidiOutput> output;
  {
    const absl::MutexLock lock(mutex_);
    output = outputs_.slots[port].open;
  }
  if (output == nullptr) return absl::UnavailableError("unplugged");
  const absl::Status status = output->Send(message);
  if (!status.ok()) {  // a dead handle: the next scan opens it again
    const absl::MutexLock lock(mutex_);
    Slot<MidiOutput>& slot = outputs_.slots[port];
    if (slot.open == output) slot.open = nullptr;
  }
  return status;
}

template <typename Open>
MidiPorts::Table MidiPorts::MakeTable(const Side<Open>& side) {
  Table table;
  for (const MidiPortInfo& port : side.seen) {
    Device device{.id = Id(port), .name = port.name, .ports = {}};
    for (const auto& [number, slot] : side.slots) {
      if (slot.open != nullptr && slot.handle == port.handle) {
        device.ports.push_back(number);
      }
    }
    table.devices.push_back(std::move(device));
  }
  for (const auto& [number, slot] : side.slots) {
    table.ports[number] = {.name = slot.name, .online = slot.open != nullptr};
  }
  return table;
}

MidiPorts::Table MidiPorts::Outputs() const {
  const absl::MutexLock lock(mutex_);
  return MakeTable(outputs_);
}

MidiPorts::Table MidiPorts::Inputs() const {
  const absl::MutexLock lock(mutex_);
  return MakeTable(inputs_);
}

}  // namespace wsc_server

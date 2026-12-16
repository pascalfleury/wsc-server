#include "src/midi_ports/midi_ports.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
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

MidiPorts::MidiPorts(Names names) {
  const absl::MutexLock lock(mutex_);
  for (auto& [number, name] : names) slots_[number].name = std::move(name);
}

void MidiPorts::Start(MakeSystem make_system) {
  thread_ = std::jthread([this, make_system = std::move(make_system)](
                             const std::stop_token& stop) mutable {
    const absl::StatusOr<std::unique_ptr<MidiSystem>> system = make_system();
    if (!system.ok()) {
      LOG(WARNING) << "no MIDI output: " << system.status();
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
    // The outputs go before their system, on its thread.
    const absl::MutexLock lock(mutex_);
    for (auto& [number, slot] : slots_) slot.output = nullptr;
  });
}

void MidiPorts::Scan(MidiSystem& system) {
  const std::vector<MidiPortInfo> ports = system.Outputs();
  // Only this thread changes the slots' handles; opening may take a while,
  // so not under the lock, which Send() needs.
  std::map<uint8_t, Slot> slots;
  {
    const absl::MutexLock lock(mutex_);
    seen_ = ports;
    for (auto& [number, slot] : slots_) {
      const MidiPortInfo* port = Find(ports, slot.name);
      if (slot.output != nullptr &&
          (port == nullptr || port->handle != slot.handle)) {
        LOG(INFO) << "MIDI port " << static_cast<int>(number) << " \""
                  << slot.name << "\" is unplugged";
        slot.output = nullptr;
      }
    }
    slots = slots_;
  }
  for (auto& [number, slot] : slots) {
    const MidiPortInfo* port = Find(ports, slot.name);
    if (port == nullptr || slot.output != nullptr) continue;
    absl::StatusOr<std::unique_ptr<MidiOutput>> output = system.Open(*port);
    if (!output.ok()) {
      LOG_EVERY_N_SEC(WARNING, 60)
          << "MIDI port " << static_cast<int>(number) << " \"" << slot.name
          << "\" does not open: " << output.status();
      continue;
    }
    LOG(INFO) << "MIDI port " << static_cast<int>(number) << " is \""
              << Id(*port) << "\"";
    const absl::MutexLock lock(mutex_);
    slots_[number].handle = port->handle;
    slots_[number].output = *std::move(output);
  }
}

absl::Status MidiPorts::Check(uint8_t port) const {
  const absl::MutexLock lock(mutex_);
  const auto it = slots_.find(port);
  if (it == slots_.end()) {
    return wsc::Error(wsc::ErrorCode::kNoRoute,
                      absl::StrCat("no MIDI port has the number ", port,
                                   " in /outputs/midi/ports"));
  }
  if (it->second.output == nullptr) {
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
    output = slots_[port].output;
  }
  if (output == nullptr) return absl::UnavailableError("unplugged");
  const absl::Status status = output->Send(message);
  if (!status.ok()) {  // a dead handle: the next scan opens it again
    const absl::MutexLock lock(mutex_);
    Slot& slot = slots_[port];
    if (slot.output == output) slot.output = nullptr;
  }
  return status;
}

std::vector<MidiPorts::Device> MidiPorts::Devices() const {
  const absl::MutexLock lock(mutex_);
  std::vector<Device> devices;
  for (const MidiPortInfo& port : seen_) {
    Device device{.id = Id(port), .name = port.name, .ports = {}};
    for (const auto& [number, slot] : slots_) {
      if (slot.output != nullptr && slot.handle == port.handle) {
        device.ports.push_back(number);
      }
    }
    devices.push_back(std::move(device));
  }
  return devices;
}

std::map<uint8_t, MidiPorts::Port> MidiPorts::Ports() const {
  const absl::MutexLock lock(mutex_);
  std::map<uint8_t, Port> ports;
  for (const auto& [number, slot] : slots_) {
    ports[number] = {.name = slot.name, .online = slot.output != nullptr};
  }
  return ports;
}

}  // namespace wsc_server

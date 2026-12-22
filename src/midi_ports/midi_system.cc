// The only file that sees libremidi, and the only one built with exceptions
// (D-43). Every call into the library goes through Guard().
#include "src/midi_ports/midi_system.h"

#include <algorithm>
#include <cstdint>
#include <exception>
#include <libremidi/libremidi.hpp>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"

namespace wsc_server {
namespace {

constexpr std::string_view kClientName = "wsc-server";

// Runs `call`; an exception becomes an error.
absl::Status Guard(std::string_view what, auto call) noexcept {
  try {
    return call();
  } catch (const std::exception& e) {
    return absl::InternalError(absl::StrCat(what, ": ", e.what()));
  } catch (...) {
    return absl::InternalError(absl::StrCat(what, ": unknown error"));
  }
}

absl::Status ToStatus(std::string_view what, const stdx::error& error) {
  if (!error.is_set()) return absl::OkStatus();
  const auto message = error.message();
  return absl::UnavailableError(absl::StrCat(
      what, ": ", std::string_view(message.data(), message.size())));
}

std::string Location(const libremidi::container_identifier& container) {
  if (const auto* text = std::get_if<std::string>(&container)) return *text;
  if (const auto* id = std::get_if<std::uint64_t>(&container)) {
    return absl::StrCat(absl::Hex(*id));
  }
  return {};
}

class LibremidiOutput final : public MidiOutput {
 public:
  explicit LibremidiOutput(std::unique_ptr<libremidi::midi_out> out)
      : out_(std::move(out)) {}

  absl::Status Send(std::span<const uint8_t> message) override {
    const absl::MutexLock lock(mutex_);
    return Guard("MIDI send", [&] {
      return ToStatus("MIDI send",
                      out_->send_message(message.data(), message.size()));
    });
  }

 private:
  absl::Mutex mutex_;  // the library takes one message at a time
  std::unique_ptr<libremidi::midi_out> out_;
};

class LibremidiInput final : public MidiInput {
 public:
  explicit LibremidiInput(OnMessage on_message)
      : on_message_(std::move(on_message)) {}

  absl::Status Open(const libremidi::input_port& port,
                    const std::string& name) {
    return Guard("MIDI open", [&] {
      libremidi::input_configuration config;
      config.ignore_sysex = false;  // MSC
      config.on_message = [this](const libremidi::message& message) {
        (void)Guard("MIDI input", [&] {
          on_message_(std::span(message.bytes.data(), message.bytes.size()));
          return absl::OkStatus();
        });
      };
      config.on_error = [](std::string_view, const auto&) {};  // returned
      config.on_warning = [](std::string_view, const auto&) {};
      auto api = libremidi::midi1::in_default_configuration();
      libremidi::set_client_name(api, std::string(kClientName));
      in_.emplace(config, std::move(api));
      return ToStatus("MIDI open", in_->open_port(port, name));
    });
  }

 private:
  OnMessage on_message_;
  std::optional<libremidi::midi_in> in_;  // last: its thread uses the above
};

// The ports of one direction, kept from the observer's reports. Thread-safe.
template <typename Port>
class PortList {
 public:
  void Add(const Port& port) noexcept {
    (void)Guard("MIDI port added", [&] {
      // Our own clients: an output can also be read from.
      if (port.device_name == kClientName) return absl::OkStatus();
      const absl::MutexLock lock(mutex_);
      ports_.push_back({.handle = ++last_handle_, .port = port});
      return absl::OkStatus();
    });
  }

  void Remove(const Port& port) noexcept {
    (void)Guard("MIDI port removed", [&] {
      const absl::MutexLock lock(mutex_);
      // WinMM's port numbers shift, so its names count too.
      std::erase_if(ports_, [&port](const Entry& known) {
        return known.port.port == port.port &&
               known.port.display_name == port.display_name;
      });
      return absl::OkStatus();
    });
  }

  // Replaces the list; the OS's port numbers tell the ports apart.
  void Set(std::vector<Port> ports) {
    const absl::MutexLock lock(mutex_);
    ports_.clear();
    for (Port& port : ports) {
      if (port.device_name == kClientName) continue;
      ports_.push_back({.handle = port.port, .port = std::move(port)});
    }
  }

  std::vector<MidiPortInfo> Infos() const {
    const absl::MutexLock lock(mutex_);
    std::vector<MidiPortInfo> infos;
    infos.reserve(ports_.size());
    for (const Entry& e : ports_) {
      infos.push_back({.handle = e.handle,
                       .name = e.port.display_name.empty()
                                   ? e.port.port_name
                                   : e.port.display_name,
                       .location = Location(e.port.container)});
    }
    return infos;
  }

  absl::StatusOr<Port> Find(uint64_t handle) const {
    const absl::MutexLock lock(mutex_);
    const auto it = std::ranges::find(ports_, handle, &Entry::handle);
    if (it == ports_.end()) return absl::NotFoundError("the MIDI port is gone");
    return it->port;
  }

 private:
  struct Entry {
    uint64_t handle;
    Port port;
  };

  mutable absl::Mutex mutex_;
  std::vector<Entry> ports_ ABSL_GUARDED_BY(mutex_);
  uint64_t last_handle_ ABSL_GUARDED_BY(mutex_) = 0;
};

class LibremidiSystem final : public MidiSystem {
 public:
  absl::Status Start() {
    return Guard("MIDI", [this]() -> absl::Status {
      libremidi::observer_configuration config;
      config.track_virtual = true;
      config.track_network = true;
      config.on_error = [this](std::string_view text, const auto&) {
        error_ = std::string(text);
      };
      config.on_warning = [](std::string_view, const auto&) {};
      // On a thread of the library, except on macOS.
      config.output_added = [this](const libremidi::output_port& port) {
        outputs_.Add(port);
      };
      config.output_removed = [this](const libremidi::output_port& port) {
        outputs_.Remove(port);
      };
      config.input_added = [this](const libremidi::input_port& port) {
        inputs_.Add(port);
      };
      config.input_removed = [this](const libremidi::input_port& port) {
        inputs_.Remove(port);
      };
      auto api = libremidi::midi1::observer_default_configuration();
      libremidi::set_client_name(api, std::string(kClientName));
      observer_.emplace(config, std::move(api));
      if (observer_->get_current_api() == libremidi::API::DUMMY) {
        return absl::UnavailableError("this computer has no MIDI");
      }
      if (!error_.empty()) return absl::UnavailableError(error_);
      return absl::OkStatus();
    });
  }

  std::vector<MidiPortInfo> Outputs() override {
    Refresh();
    return outputs_.Infos();
  }

  std::vector<MidiPortInfo> Inputs() override {
    Refresh();
    return inputs_.Infos();
  }

  absl::StatusOr<std::unique_ptr<MidiOutput>> OpenOutput(
      const MidiPortInfo& info) override {
    const absl::StatusOr<libremidi::output_port> port =
        outputs_.Find(info.handle);
    if (!port.ok()) return port.status();
    std::unique_ptr<MidiOutput> output;
    absl::Status opened = Guard("MIDI open", [&]() -> absl::Status {
      libremidi::output_configuration config;
      config.on_error = [](std::string_view, const auto&) {};  // returned
      config.on_warning = [](std::string_view, const auto&) {};
      auto api = libremidi::midi1::out_default_configuration();
      libremidi::set_client_name(api, std::string(kClientName));
      auto out = std::make_unique<libremidi::midi_out>(config, std::move(api));
      const absl::Status status =
          ToStatus("MIDI open", out->open_port(*port, info.name));
      if (status.ok()) {
        output = std::make_unique<LibremidiOutput>(std::move(out));
      }
      return status;
    });
    if (!opened.ok()) return opened;
    return output;
  }

  absl::StatusOr<std::unique_ptr<MidiInput>> OpenInput(
      const MidiPortInfo& info, MidiInput::OnMessage on_message) override {
    const absl::StatusOr<libremidi::input_port> port =
        inputs_.Find(info.handle);
    if (!port.ok()) return port.status();
    auto input = std::make_unique<LibremidiInput>(std::move(on_message));
    absl::Status opened = input->Open(*port, info.name);
    if (!opened.ok()) return opened;
    return input;
  }

 private:
  // CoreMIDI reports a removed port without its identity, so ask for the
  // lists; that also lets its notifications in on this thread.
  void Refresh() {
#ifdef __APPLE__
    const absl::Status listed = Guard("MIDI ports", [this] {
      outputs_.Set(observer_->get_output_ports());
      inputs_.Set(observer_->get_input_ports());
      return absl::OkStatus();
    });
    LOG_IF_EVERY_N_SEC(WARNING, !listed.ok(), 60) << listed;
#endif
  }

  PortList<libremidi::output_port> outputs_;
  PortList<libremidi::input_port> inputs_;
  std::string error_;  // while starting
  // Last: its callbacks use the members above until it is destroyed.
  std::optional<libremidi::observer> observer_;
};

}  // namespace

absl::StatusOr<std::unique_ptr<MidiSystem>> MakeMidiSystem() {
  auto system = std::make_unique<LibremidiSystem>();
  if (absl::Status status = system->Start(); !status.ok()) return status;
  return system;
}

}  // namespace wsc_server

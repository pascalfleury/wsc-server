#include "src/translators/midi/midi_to_wsc.h"

#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "absl/strings/str_cat.h"
#include "libwsc/address.h"
#include "libwsc/types.h"
#include "src/config/config_error.h"
#include "src/feedback/feedback.h"
#include "src/midi/midi.h"
#include "src/outputs/address_pattern.h"
#include "src/outputs/midi/midi_map.h"
#include "src/outputs/target_map.h"

namespace wsc_server {
namespace {

using config::Json;
using Indices = AddressPattern::Indices;

// 0-127 as 0-1, with no more digits than it has.
double Level(uint8_t value) { return std::round(value * 1e4 / 127) / 1e4; }

std::string_view KindName(midi::Kind kind) {
  switch (kind) {
    case midi::Kind::kNote:
      return "note";
    case midi::Kind::kControlChange:
      return "control_change";
    case midi::Kind::kProgramChange:
      break;
  }
  return "program_change";
}

std::string_view CommandName(midi::MscCommand command) {
  switch (command) {
    case midi::MscCommand::kGo:
      return "go";
    case midi::MscCommand::kStop:
      return "stop";
    case midi::MscCommand::kResume:
      return "resume";
    case midi::MscCommand::kLoad:
      return "load";
    case midi::MscCommand::kGoOff:
      break;
  }
  return "go_off";
}

wsc::CueAction ActionOf(midi::MscCommand command) {
  switch (command) {
    case midi::MscCommand::kGo:
      return wsc::CueAction::kStart;
    case midi::MscCommand::kStop:
      return wsc::CueAction::kStop;
    case midi::MscCommand::kResume:
      return wsc::CueAction::kResume;
    case midi::MscCommand::kLoad:
      return wsc::CueAction::kLoad;
    case midi::MscCommand::kGoOff:
      break;
  }
  return wsc::CueAction::kRelease;
}

// Whether a cue's `sent` value stands for the `received` one. Devices answer
// a note with a velocity of their own: only on and off count.
bool SameCue(midi::Kind kind, uint8_t sent, uint8_t received) {
  switch (kind) {
    case midi::Kind::kNote:
      return (sent > 0) == (received > 0);
    case midi::Kind::kControlChange:
      return sent == received;
    case midi::Kind::kProgramChange:
      break;
  }
  return true;
}

// The indices of the WSC address that `target` sends as `event`; nullopt
// when it sends something else.
std::optional<Indices> Match(const ChannelTarget& target, bool cue,
                             const midi::ChannelEvent& event) {
  if (target.kind != event.kind) return std::nullopt;
  Indices indices;
  if (!target.channel) {
    indices.push_back(event.channel);
  } else if (*target.channel != event.channel) {
    return std::nullopt;
  }
  // A parameter's program is its value.
  if (event.kind == midi::Kind::kProgramChange && !cue) return indices;
  if (!target.number) {
    indices.push_back(event.number);
  } else if (*target.number != event.number) {
    return std::nullopt;
  }
  if (cue && !SameCue(event.kind, target.value, event.value)) {
    return std::nullopt;
  }
  return indices;
}

std::optional<Indices> Match(const MscTarget& target,
                             const midi::ShowControlEvent& event) {
  if (target.device_id != midi::kMscAllCall &&
      target.device_id != event.device_id) {
    return std::nullopt;
  }
  if (target.format != midi::MscFormat::kAll && target.format != event.format) {
    return std::nullopt;
  }
  Indices indices;
  if (!target.list.empty()) {
    const auto list = MatchTemplate(target.list, event.list);
    if (!list) return std::nullopt;
    indices = list->indices;
  }
  const auto cue = MatchTemplate(target.cue, event.cue);
  if (!cue) return std::nullopt;
  indices.insert(indices.end(), cue->indices.begin(), cue->indices.end());
  return indices;
}

Feedback Base(uint8_t port) {
  return {.message = {{"source", "midi"}, {"port", port}}, .address = {}};
}

// The feedback for the address that a map entry sends as this message;
// nullopt when the message does not tell all of its indices.
std::optional<Feedback> Mapped(uint8_t port, const MidiMapping& mapping,
                               const std::optional<Indices>& indices) {
  if (!indices || indices->size() != mapping.address.index_count()) {
    return std::nullopt;
  }
  Feedback feedback = Base(port);
  feedback.address = mapping.address.Fill(*indices);
  feedback.message["address"] = feedback.address;
  feedback.event = mapping.cue;
  return feedback;
}

Feedback FromChannel(uint8_t port, const midi::ChannelEvent& event,
                     std::span<const MidiMapping> map) {
  const bool program = event.kind == midi::Kind::kProgramChange;
  for (const MidiMapping& mapping : map) {
    if (mapping.port && *mapping.port != port) continue;
    const auto* target = std::get_if<ChannelTarget>(&mapping.target);
    if (target == nullptr) continue;
    std::optional<Feedback> feedback =
        Mapped(port, mapping, Match(*target, mapping.cue, event));
    if (!feedback) continue;
    if (mapping.cue) {
      if (mapping.action) {
        feedback->message["action"] = ActionName(*mapping.action);
      }
    } else if (program) {
      feedback->message["value"] = event.number;
    } else {
      feedback->message["value"] = Level(event.value);
    }
    return *std::move(feedback);
  }
  Feedback feedback = Base(port);
  feedback.message["message"] = KindName(event.kind);
  feedback.message["channel"] = event.channel;
  feedback.message["number"] = event.number;
  if (!program) feedback.message["value"] = event.value;
  feedback.event = event.kind != midi::Kind::kControlChange;
  return feedback;
}

// <domain>.cue.N, which the output sends in this way without an entry.
std::optional<std::string> PlainCue(const midi::ShowControlEvent& event) {
  if (event.format == midi::MscFormat::kAll || !ParseIndex(event.cue)) {
    return std::nullopt;
  }
  for (uint8_t domain = wsc::token::kFirstDomain;
       domain <= wsc::token::kLastDomain; ++domain) {
    if (MscFormatOf(domain) == event.format) {
      return absl::StrCat(wsc::TokenName(domain), ".cue.", event.cue);
    }
  }
  return std::nullopt;
}

Feedback FromShowControl(uint8_t port, const midi::ShowControlEvent& event,
                         std::span<const MidiMapping> map) {
  const auto with_cue = [&event](Feedback feedback) {
    feedback.message["action"] = ActionName(ActionOf(event.command));
    if (!event.list.empty()) feedback.message["list"] = event.list;
    feedback.event = true;
    return feedback;
  };
  for (const MidiMapping& mapping : map) {
    if (mapping.port && *mapping.port != port) continue;
    if (mapping.action && *mapping.action != ActionOf(event.command)) continue;
    const auto* target = std::get_if<MscTarget>(&mapping.target);
    if (target == nullptr) continue;
    if (std::optional<Feedback> feedback =
            Mapped(port, mapping, Match(*target, event))) {
      return with_cue(*std::move(feedback));
    }
  }
  Feedback feedback = Base(port);
  if (std::optional<std::string> address = PlainCue(event)) {
    feedback.address = *std::move(address);
    feedback.message["address"] = feedback.address;
    return with_cue(std::move(feedback));
  }
  feedback.message["message"] = "msc";
  feedback.message["device_id"] = event.device_id;
  feedback.message["format"] = static_cast<uint8_t>(event.format);
  feedback.message["command"] = CommandName(event.command);
  if (!event.cue.empty()) feedback.message["cue"] = event.cue;
  if (!event.list.empty()) feedback.message["list"] = event.list;
  feedback.event = true;
  return feedback;
}

}  // namespace

Feedback MidiToWsc(uint8_t port, const midi::Event& event,
                   std::span<const MidiMapping> map) {
  if (const auto* msc = std::get_if<midi::ShowControlEvent>(&event)) {
    return FromShowControl(port, *msc, map);
  }
  return FromChannel(port, std::get<midi::ChannelEvent>(event), map);
}

}  // namespace wsc_server

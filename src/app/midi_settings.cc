#include "src/app/midi_settings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "libwsc/address.h"
#include "src/app/target_map_settings.h"
#include "src/common/address_pattern.h"
#include "src/common/config_error.h"
#include "src/config/json_pointer.h"
#include "src/midi/midi.h"
#include "src/outputs/midi/midi_map.h"

namespace wsc_server {
namespace {

using config::Json;
using config::ValueError;

constexpr std::string_view kIndex = "{index}";
constexpr std::string_view kMsc = "msc";

constexpr auto kKinds = std::to_array<std::pair<std::string_view, midi::Kind>>(
    {{"note", midi::Kind::kNote},
     {"control_change", midi::Kind::kControlChange},
     {"program_change", midi::Kind::kProgramChange}});

constexpr auto kFormats =
    std::to_array<std::pair<std::string_view, midi::MscFormat>>(
        {{"lighting", midi::MscFormat::kLighting},
         {"sound", midi::MscFormat::kSound},
         {"machinery", midi::MscFormat::kMachinery},
         {"video", midi::MscFormat::kVideo},
         {"projection", midi::MscFormat::kProjection},
         {"process_control", midi::MscFormat::kProcessControl},
         {"pyro", midi::MscFormat::kPyro},
         {"all", midi::MscFormat::kAll}});

Json IntegerSchema(int minimum, int maximum, std::string_view description) {
  return {{"type", "integer"},
          {"minimum", minimum},
          {"maximum", maximum},
          {"description", description}};
}

Json IndexOr(Json integer) {
  integer["type"] = {"integer", "string"};
  integer["maxLength"] = 32;  // "{index}" and an offset
  return integer;
}

// The integer at `key`, or nullopt with `uses_index` counted for "{index}".
std::optional<uint8_t> ReadNumber(const Json& entry, std::string_view key,
                                  std::string_view code, size_t& uses_index,
                                  EntryErrors& fail) {
  const Json& value = entry[key];
  if (value.is_number()) return value.get<uint8_t>();
  if (value.get<std::string>() == kIndex) {
    ++uses_index;
  } else {
    fail(key, code, "a number, or \"{index}\"");
  }
  return std::nullopt;
}

ChannelTarget ReadChannelTarget(const Json& entry, midi::Kind kind, bool cue,
                                size_t& uses_index, EntryErrors& fail) {
  ChannelTarget target{.kind = kind, .channel = 1, .number = 0};
  if (entry.contains("channel")) {
    target.channel =
        ReadNumber(entry, "channel", "bad_channel", uses_index, fail);
  }
  const bool program = kind == midi::Kind::kProgramChange;
  if (program && !cue) {  // its value is the program
    fail.IfPresent(entry, {"number"}, "program_change param");
  } else if (entry.contains("number")) {
    target.number = ReadNumber(entry, "number", "bad_number", uses_index, fail);
  } else {
    fail("number", "bad_number", "number is missing");
  }
  if (!cue) {
    fail.IfPresent(entry, {"value"}, "param");
  } else if (program) {
    fail.IfPresent(entry, {"value"}, "program_change");
  } else {
    target.value = entry.value("value", target.value);
  }
  return target;
}

// Checks a cue or list number with its {index} fields; counts them.
std::string ReadCueNumber(const Json& entry, std::string_view key,
                          size_t& uses_index, EntryErrors& fail) {
  std::string text = entry.value(key, "");
  std::string plain = text;
  for (size_t at = plain.find(kIndex); at != std::string::npos;
       at = plain.find(kIndex)) {
    plain.replace(at, kIndex.size(), "0");
    ++uses_index;
  }
  if (const absl::Status status = midi::CheckCueNumber(plain); !status.ok()) {
    fail(key, "bad_cue",
         absl::StrCat(status.message(), ", and {index} fields"));
  }
  return text;
}

MscTarget ReadMscTarget(const Json& entry, std::string_view address,
                        size_t& uses_index, EntryErrors& fail) {
  MscTarget target{.device_id = entry.value("device_id", midi::kMscAllCall),
                   .format = midi::MscFormat::kAll,
                   .list = {},
                   .cue = {}};
  const std::string format = entry.value("format", "");
  const std::string_view domain = address.substr(0, address.find('.'));
  for (uint8_t token = wsc::token::kFirstDomain;
       token <= wsc::token::kLastDomain; ++token) {
    if (wsc::TokenName(token) == domain) target.format = MscFormatOf(token);
  }
  for (const auto& [name, known] : kFormats) {
    if (name == format) target.format = known;
  }
  if (entry.contains("list")) {
    target.list = ReadCueNumber(entry, "list", uses_index, fail);
  }
  target.cue = ReadCueNumber(entry, "cue", uses_index, fail);
  return target;
}

// Reads one entry; nullopt after adding to `errors`.
std::optional<MidiMapping> ReadEntry(const Json& entry, const std::string& at,
                                     std::vector<ValueError>& errors) {
  EntryErrors fail(at, errors);
  const std::string address = entry["address"].get<std::string>();
  absl::StatusOr<AddressPattern> pattern = AddressPattern::Parse(address);
  if (!pattern.ok()) {
    fail("address", "bad_address", pattern.status().message());
    return std::nullopt;  // the other checks need it
  }
  const bool cue = entry["message"].get<std::string>() == "cue";
  const std::string send = entry["send"].get<std::string>();
  MidiMapping mapping{.address = *std::move(pattern),
                      .port = std::nullopt,
                      .cue = cue,
                      .action = std::nullopt,
                      .target = ChannelTarget{},
                      .on_loss = std::nullopt};
  if (entry.contains("port")) mapping.port = entry["port"].get<uint8_t>();
  if (cue) {
    fail.IfPresent(entry, {"on_loss", "safe_value"}, "cue");
  } else {
    fail.IfPresent(entry, {"action"}, "param");
  }
  if (cue && entry.contains("action")) {
    mapping.action = ActionNamed(entry["action"].get<std::string>());
  }

  size_t uses_index = 0;
  if (send == kMsc) {
    if (!cue) fail("send", "wrong_message", "MSC carries only cues");
    fail.IfPresent(entry, {"channel", "number", "value"}, kMsc);
    mapping.target = ReadMscTarget(entry, address, uses_index, fail);
  } else {
    fail.IfPresent(entry, {"device_id", "format", "list", "cue"}, send);
    if (cue && !mapping.action) {
      fail("action", "no_action",
           "without an action, a stop would send the same as a start");
    }
    for (const auto& [name, kind] : kKinds) {
      if (name != send) continue;
      mapping.target = ReadChannelTarget(entry, kind, cue, uses_index, fail);
    }
  }
  if (uses_index > mapping.address.index_count()) {
    fail("address", "bad_index",
         absl::StrCat("the entry has ", uses_index, " {index}, the address ",
                      mapping.address.index_count(), " INDEX"));
  }
  if (!cue && CheckLoss(entry, fail) && entry.contains("on_loss")) {
    mapping.on_loss = MidiLoss{};
    if (entry.contains("safe_value")) {
      mapping.on_loss->safe_value = entry["safe_value"].get<uint8_t>();
    }
  }
  if (fail.any()) return std::nullopt;
  return mapping;
}

}  // namespace

Json MidiPortsSchema(std::string_view description) {
  return {{"type", "object"},
          {"description",
           absl::StrCat(description,
                        " /info/midi lists the names. Where devices have the "
                        "same name, use the port's id: name@location.")},
          {"x-error-codes", {{"bad_port_number", Json::array()}}},
          {"maxProperties", 256},  // port numbers 0-255
          {"additionalProperties",
           {{"type", "string"},
            {"minLength", 1},
            {"maxLength", 256},
            {"description", "The name or id of a port."}}}};
}

Json MidiMapSchema() {
  Json send = StringSchema("The MIDI message to send.");
  for (const auto& [name, kind] : kKinds) send["enum"].push_back(name);
  send["enum"].push_back(kMsc);
  Json format = StringSchema(
      "MSC: the device family; without it, that of the address's domain.");
  for (const auto& [name, known] : kFormats) format["enum"].push_back(name);
  return {
      {"type", "array"},
      {"maxItems", 1024},
      {"description",
       "Which MIDI message a WSC cue or parameter becomes. The first entry "
       "that matches is used. Cues for protocol MSC use the msc entries; "
       "without one, lighting.cue.42 becomes MSC cue 42 for all lighting "
       "devices. Everything else without an entry is refused."},
      {"x-error-codes",
       {{"bad_address", Json::array()},
        {"wrong_message", Json::array()},
        {"no_action", Json::array()},
        {"bad_channel", Json::array()},
        {"bad_number", Json::array()},
        {"bad_cue", Json::array()},
        {"bad_index", Json::array()},
        {"no_loss_action", Json::array()},
        {"bad_safe_value", Json::array()}}},
      {"items",
       {{"type", "object"},
        {"additionalProperties", false},
        {"required", {"address", "message", "send"}},
        {"properties",
         {{"address",
           StringSchema("WSC address in dot notation; INDEX stands for any "
                        "number: lighting.cue.INDEX.")},
          {"message", MessageSchema()},
          {"port", IntegerSchema(0, 255, "Only for messages to this port.")},
          {"action", ActionSchema()},
          {"send", std::move(send)},
          {"channel",
           IndexOr(IntegerSchema(1, 16,
                                 "MIDI channel, 1 when omitted; \"{index}\" "
                                 "takes the address's next INDEX."))},
          {"number",
           IndexOr(IntegerSchema(0, 127,
                                 "Note, controller or program, counted from "
                                 "0; \"{index}\" takes the next INDEX. A "
                                 "parameter's program is its value."))},
          {"value", IntegerSchema(0, 127,
                                  "Cues: velocity or controller value, 127 "
                                  "when omitted; note with 0 is note off.")},
          {"device_id", IntegerSchema(0, 127,
                                      "MSC: the device, 127 (all) when "
                                      "omitted.")},
          {"format", std::move(format)},
          {"list", StringSchema("MSC: the cue list, e.g. \"1\" or "
                                "\"{index}\".")},
          {"cue", StringSchema("MSC: the cue, e.g. \"{index}\" or "
                               "\"{index}.5\"; takes the INDEX after the "
                               "list's.")},
          {"on_loss", OnLossSchema()},
          {"safe_value",
           IntegerSchema(0, 127, "Sent when the source is lost.")}}}}}};
}

std::map<uint8_t, std::string> ReadMidiPorts(const Json& ports,
                                             std::string_view at,
                                             std::vector<ValueError>& errors) {
  std::map<uint8_t, std::string> names;
  for (const auto& [key, name] : ports.items()) {
    int number = -1;
    // One spelling per number: no "+1" or "01".
    if (!absl::SimpleAtoi(key, &number) || number < 0 || number > 255 ||
        absl::StrCat(number) != key) {
      errors.push_back(
          {.path = absl::StrCat(
               at, config::FormatPointer(std::vector<std::string>{key})),
           .code = "bad_port_number",
           .message = absl::StrCat("\"", key, "\" is no number from 0 to 255"),
           .params = Json::object()});
      continue;
    }
    names[static_cast<uint8_t>(number)] = name.get<std::string>();
  }
  return names;
}

std::vector<MidiMapping> ReadMidiMap(const Json& map, std::string_view at,
                                     std::vector<ValueError>& errors) {
  std::vector<MidiMapping> entries;
  for (size_t i = 0; i < map.size(); ++i) {
    if (std::optional<MidiMapping> entry =
            ReadEntry(map[i], absl::StrCat(at, "/", i), errors)) {
      entries.push_back(*std::move(entry));
    }
  }
  return entries;
}

}  // namespace wsc_server

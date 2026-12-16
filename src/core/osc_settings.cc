#include "src/core/osc_settings.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc/address.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "src/config/config_error.h"
#include "src/osc/osc.h"
#include "src/outputs/address_pattern.h"
#include "src/outputs/datagram_sender.h"
#include "src/outputs/osc/osc_map.h"

namespace wsc_server {
namespace {

using config::Json;
using config::ValueError;

constexpr auto kTypes = std::to_array<std::pair<std::string_view, OscType>>(
    {{"int32", OscType::kInt32},
     {"int64", OscType::kInt64},
     {"float32", OscType::kFloat32},
     {"float64", OscType::kFloat64},
     {"bool", OscType::kBool},
     {"string", OscType::kString}});

constexpr std::array kActions = {
    wsc::CueAction::kLoad,  wsc::CueAction::kStart,  wsc::CueAction::kStop,
    wsc::CueAction::kPause, wsc::CueAction::kResume, wsc::CueAction::kRelease};

Json String(std::string_view description) {
  return {{"type", "string"}, {"description", description}};
}

// The schema allows only known names.
OscType TypeNamed(std::string_view name) {
  for (const auto& [text, type] : kTypes) {
    if (name == text) return type;
  }
  return OscType::kString;
}

wsc::CueAction ActionNamed(std::string_view name) {
  for (const wsc::CueAction action : kActions) {
    if (name == ActionName(action)) return action;
  }
  return wsc::CueAction::kStart;
}

absl::StatusOr<osc::Argument> ReadSafeValue(const Json& value, OscType type) {
  if (value.is_string() != (type == OscType::kString)) {
    return absl::InvalidArgumentError("safe_value is not of `type`");
  }
  if (value.is_string()) {
    std::string text = value.get<std::string>();
    if (text.find('\0') != std::string::npos) {
      return absl::InvalidArgumentError("an OSC string cannot hold a 0 byte");
    }
    return osc::Argument(std::move(text));
  }
  if (value.is_boolean()) return ToArgument(value.get<bool>() ? 1 : 0, type);
  return ToArgument(value.get<double>(), type);
}

// Reads one entry; nullopt after adding to `errors`.
std::optional<OscMapping> ReadEntry(const Json& entry, const std::string& at,
                                    std::vector<ValueError>& errors) {
  const size_t errors_before = errors.size();
  const auto fail = [&](std::string_view key, std::string_view code,
                        std::string_view message) {
    errors.push_back({.path = absl::StrCat(at, "/", key),
                      .code = std::string(code),
                      .message = std::string(message),
                      .params = Json::object()});
  };

  const std::string address = entry["address"].get<std::string>();
  absl::StatusOr<AddressPattern> pattern = AddressPattern::Parse(address);
  if (!pattern.ok()) {
    fail("address", "bad_address", pattern.status().message());
    return std::nullopt;  // the other checks need it
  }
  const bool cue = entry["message"] == "cue";
  OscMapping mapping{.address = *std::move(pattern),
                     .destination = std::nullopt,
                     .cue = cue,
                     .action = std::nullopt,
                     .path = entry["path"].get<std::string>(),
                     .type = std::nullopt,
                     .on_loss = std::nullopt};

  if (entry.contains("destination")) {
    const absl::StatusOr<wsc::Ipv4AddrData> to = wsc::ParseIpv4AddrData(
        entry["destination"].get<std::string>(), osc::kPort);
    if (to.ok()) {
      const wsc::Ipv4AddrData& a = *to;
      mapping.destination = {.address = {a[0], a[1], a[2], a[3]},
                             .port = static_cast<uint16_t>((a[4] << 8) | a[5])};
    } else {
      fail("destination", "bad_destination", to.status().message());
    }
  }
  if (const absl::Status path =
          CheckOscPath(mapping.path, mapping.address.index_count(), cue);
      !path.ok()) {
    fail("path", "bad_path", path.message());
  }
  for (const std::string_view key :
       cue ? std::vector<std::string_view>{"type", "on_loss", "safe_value"}
           : std::vector<std::string_view>{"action"}) {
    if (entry.contains(key)) {
      fail(key, "wrong_message",
           absl::StrCat("a ", cue ? "cue" : "param", " entry has no ", key));
    }
  }
  if (entry.contains("action")) {
    mapping.action = ActionNamed(entry["action"].get<std::string>());
  }
  if (entry.contains("type")) {
    mapping.type = TypeNamed(entry["type"].get<std::string>());
  }

  const std::string loss = entry.value("on_loss", "");
  if (!loss.empty()) mapping.on_loss = OscLoss{};
  const std::string_view domain =
      std::string_view(address).substr(0, address.find('.'));
  const bool machine = domain == wsc::TokenName(wsc::token::kMotion) ||
                       domain == wsc::TokenName(wsc::token::kEnv);
  if (!cue && machine && loss.empty()) {
    fail("on_loss", "no_loss_action",
         "a motion or env parameter needs on_loss (F-29)");
  }
  if (!cue && (loss == "safe_value") != entry.contains("safe_value")) {
    fail("safe_value", "bad_safe_value",
         "on_loss safe_value and safe_value go together");
  } else if (!cue && loss == "safe_value") {
    if (!mapping.type) {
      fail("type", "bad_safe_value", "safe_value needs a type");
    } else if (absl::StatusOr<osc::Argument> value =
                   ReadSafeValue(entry["safe_value"], *mapping.type);
               value.ok()) {
      mapping.on_loss = OscLoss{.safe_value = *std::move(value)};
    } else {
      fail("safe_value", "bad_safe_value", value.status().message());
    }
  }
  if (errors.size() != errors_before) return std::nullopt;
  return mapping;
}

}  // namespace

Json OscMapSchema() {
  Json types = Json::array();
  for (const auto& [name, type] : kTypes) types.push_back(name);
  Json actions = Json::array();
  for (const wsc::CueAction action : kActions) {
    actions.push_back(ActionName(action));
  }
  Json type = String(
      "The OSC argument's type; without it, the one closest to the WSC "
      "value's.");
  type["enum"] = std::move(types);
  Json action = String("Only cues with this action; without it, every action.");
  action["enum"] = std::move(actions);
  return {
      {"type", "array"},
      {"description",
       "Which OSC message a WSC cue or parameter becomes. The first entry that "
       "matches is used; without one, the OSC address is the WSC address with "
       "slashes, and a cue's ends with its action: /lighting/cue/42/START."},
      {"x-error-codes",
       {{"bad_address", Json::array()},
        {"bad_destination", Json::array()},
        {"bad_path", Json::array()},
        {"wrong_message", Json::array()},
        {"no_loss_action", Json::array()},
        {"bad_safe_value", Json::array()}}},
      {"items",
       {{"type", "object"},
        {"additionalProperties", false},
        {"required", {"address", "message", "path"}},
        {"properties",
         {{"address", String("WSC address in dot notation; INDEX stands for "
                             "any number: lighting.cue.INDEX.")},
          {"message", {{"type", "string"}, {"enum", {"cue", "param"}}}},
          {"destination",
           String("Only for messages to this a.b.c.d[:port]; port 8000 when "
                  "omitted.")},
          {"action", std::move(action)},
          {"path", String("OSC address. Each {index} takes the next INDEX, "
                          "{action} the cue's action: /eos/cue/{index}/fire.")},
          {"type", std::move(type)},
          {"on_loss",
           {{"type", "string"},
            {"enum", {"hold", "safe_value"}},
            {"description",
             "One source at a time controls the parameter, and this happens "
             "when it is lost. Needed for motion and env addresses."}}},
          {"safe_value",
           {{"type", {"number", "boolean", "string"}},
            {"description", "Sent when the source is lost."}}}}}}}};
}

std::vector<OscMapping> ReadOscMap(const Json& map, std::string_view at,
                                   std::vector<ValueError>& errors) {
  std::vector<OscMapping> entries;
  for (size_t i = 0; i < map.size(); ++i) {
    if (std::optional<OscMapping> entry =
            ReadEntry(map[i], absl::StrCat(at, "/", i), errors)) {
      entries.push_back(*std::move(entry));
    }
  }
  return entries;
}

}  // namespace wsc_server

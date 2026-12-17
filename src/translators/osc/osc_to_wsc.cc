#include "src/translators/osc/osc_to_wsc.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

#include "absl/strings/ascii.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/str_split.h"
#include "libwsc/types.h"
#include "src/config/config_error.h"
#include "src/feedback/feedback.h"
#include "src/osc/osc.h"
#include "src/outputs/address_pattern.h"
#include "src/outputs/osc/osc_map.h"
#include "src/outputs/target_map.h"

namespace wsc_server {
namespace {

using config::Json;

Json ToJson(const osc::Value& value) {
  return std::visit(
      [](const auto& v) -> Json {
        if constexpr (std::is_same_v<std::decay_t<decltype(v)>,
                                     std::monostate>) {
          return nullptr;
        } else {
          return v;
        }
      },
      value);
}

struct Target {
  std::string address;
  bool cue;
  std::optional<wsc::CueAction> action;
};

std::optional<Target> FromMap(const std::array<uint8_t, 4>& from,
                              std::string_view path,
                              std::span<const OscMapping> map) {
  for (const OscMapping& mapping : map) {
    // A device answers from a port of its own choice.
    if (mapping.destination && mapping.destination->address != from) continue;
    const std::optional<TemplateFields> fields =
        MatchTemplate(mapping.path, path);
    if (!fields || fields->indices.size() != mapping.address.index_count()) {
      continue;
    }
    if (mapping.action && fields->action && mapping.action != fields->action) {
      continue;
    }
    return Target{.address = mapping.address.Fill(fields->indices),
                  .cue = mapping.cue,
                  .action = mapping.action ? mapping.action : fields->action};
  }
  return std::nullopt;
}

// /lighting/cue/42/START or /audio/channel/3/level.
std::optional<Target> FromPlainPath(std::string_view path) {
  std::vector<std::string_view> parts = absl::StrSplit(path.substr(1), '/');
  if (parts.size() < 2 || !AddressPattern::IsDomain(parts.front()) ||
      std::ranges::any_of(parts, &std::string_view::empty)) {
    return std::nullopt;
  }
  std::optional<wsc::CueAction> action;
  for (const wsc::CueAction known : kCueActions) {
    if (parts.back() == absl::AsciiStrToUpper(ActionName(known))) {
      action = known;
    }
  }
  if (action) parts.pop_back();
  return Target{.address = absl::StrJoin(parts, "."),
                .cue = action.has_value(),
                .action = action};
}

}  // namespace

Feedback OscToWsc(const std::array<uint8_t, 4>& from,
                  const osc::Message& message,
                  std::span<const OscMapping> map) {
  Feedback feedback{
      .message = {{"source", "osc"}, {"from", absl::StrJoin(from, ".")}},
      .address = {},
      .event = message.arguments.empty()};
  std::optional<Target> target = FromMap(from, message.address, map);
  if (!target) target = FromPlainPath(message.address);
  if (target) {
    feedback.address = target->address;
    feedback.message["address"] = target->address;
    if (target->action) {
      feedback.message["action"] = ActionName(*target->action);
    }
    feedback.event = feedback.event || target->cue;
  } else {
    feedback.message["path"] = message.address;
  }
  if (message.arguments.size() == 1) {
    feedback.message["value"] = ToJson(message.arguments.front());
  } else if (!message.arguments.empty()) {
    Json values = Json::array();
    for (const osc::Value& value : message.arguments) {
      values.push_back(ToJson(value));
    }
    feedback.message["value"] = std::move(values);
  }
  return feedback;
}

}  // namespace wsc_server

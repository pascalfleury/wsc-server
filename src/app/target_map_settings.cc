#include "src/app/target_map_settings.h"

#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>

#include "absl/strings/str_cat.h"
#include "libwsc/address.h"
#include "libwsc/types.h"
#include "src/common/config_error.h"
#include "src/outputs/target_map.h"

namespace wsc_server {

using config::Json;

void EntryErrors::operator()(std::string_view key, std::string_view code,
                             std::string_view message) {
  errors_.push_back({.path = absl::StrCat(at_, "/", key),
                     .code = std::string(code),
                     .message = std::string(message),
                     .params = Json::object()});
}

void EntryErrors::IfPresent(const Json& entry,
                            std::initializer_list<std::string_view> keys,
                            std::string_view kind) {
  for (const std::string_view key : keys) {
    if (entry.contains(key)) {
      (*this)(key, "wrong_message",
              absl::StrCat("a ", kind, " entry has no ", key));
    }
  }
}

Json StringSchema(std::string_view description) {
  return {{"type", "string"}, {"maxLength", 256}, {"description", description}};
}

Json MessageSchema() {
  Json message = StringSchema("Whether the entry is for cues or parameters.");
  message["enum"] = {"cue", "param"};
  return message;
}

Json ActionSchema() {
  Json action =
      StringSchema("Only cues with this action; without it, every action.");
  for (const wsc::CueAction known : kCueActions) {
    action["enum"].push_back(ActionName(known));
  }
  return action;
}

Json OnLossSchema() {
  Json on_loss = StringSchema(
      "One source at a time controls the parameter, and this happens when it "
      "is lost. Needed for motion and env addresses.");
  on_loss["enum"] = {"hold", "safe_value"};
  return on_loss;
}

wsc::CueAction ActionNamed(std::string_view name) {
  for (const wsc::CueAction action : kCueActions) {
    if (name == ActionName(action)) return action;
  }
  return wsc::CueAction::kStart;
}

bool CheckLoss(const Json& entry, EntryErrors& fail) {
  const std::string address = entry["address"].get<std::string>();
  const std::string_view domain =
      std::string_view(address).substr(0, address.find('.'));
  const std::string loss = entry.value("on_loss", "");
  if (loss.empty() && (domain == wsc::TokenName(wsc::token::kMotion) ||
                       domain == wsc::TokenName(wsc::token::kEnv))) {
    fail("on_loss", "no_loss_action",
         "a motion or env parameter needs on_loss (F-29)");
    return false;
  }
  if ((loss == "safe_value") != entry.contains("safe_value")) {
    fail("safe_value", "bad_safe_value",
         "on_loss safe_value and safe_value go together");
    return false;
  }
  return true;
}

}  // namespace wsc_server

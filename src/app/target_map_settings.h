#ifndef WSC_SERVER_SRC_APP_TARGET_MAP_SETTINGS_H_
#define WSC_SERVER_SRC_APP_TARGET_MAP_SETTINGS_H_

#include <cstddef>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "libwsc/types.h"
#include "src/common/config_error.h"

// What the settings of the outputs' target maps have in common (CONFIG.org,
// "Target map").
namespace wsc_server {

// Collects what is wrong with one entry, at the path `at`.
class EntryErrors {
 public:
  EntryErrors(std::string at, std::vector<config::ValueError>& errors)
      : at_(std::move(at)), errors_(errors), before_(errors.size()) {}

  void operator()(std::string_view key, std::string_view code,
                  std::string_view message);
  // "wrong_message" for each of `keys` that an entry for a `kind` ("cue",
  // "param", ...) does not have.
  void IfPresent(const config::Json& entry,
                 std::initializer_list<std::string_view> keys,
                 std::string_view kind);

  [[nodiscard]] bool any() const { return errors_.size() != before_; }

 private:
  const std::string at_;
  std::vector<config::ValueError>& errors_;
  const size_t before_;
};

config::Json StringSchema(std::string_view description);
config::Json MessageSchema();
config::Json ActionSchema();
config::Json OnLossSchema();

// The action of an entry's `action`, which passed the schema.
wsc::CueAction ActionNamed(std::string_view name);

// Whether a parameter entry's on_loss and safe_value go together, and
// on_loss is there when its address needs it (F-29).
bool CheckLoss(const config::Json& entry, EntryErrors& fail);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_APP_TARGET_MAP_SETTINGS_H_

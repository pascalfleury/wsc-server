#include "src/common/json_text.h"

#include <string>
#include <string_view>

#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "src/common/config_error.h"

namespace wsc_server::config {

absl::StatusOr<Json> ParseJson(std::string_view text, int max_depth) {
  bool too_deep = false;
  Json json = Json::parse(
      text,
      [&too_deep, max_depth](int depth, Json::parse_event_t /*event*/,
                             Json& /*parsed*/) {
        too_deep = too_deep || depth > max_depth;
        return !too_deep;
      },
      /*allow_exceptions=*/false);
  if (too_deep) {
    return Error(
        kBadJson,
        absl::StrCat("the JSON nests deeper than ", max_depth, " levels"),
        {{"limit", max_depth}});
  }
  if (json.is_discarded()) return Error(kBadJson, "the text is not JSON");
  return json;
}

std::string DumpJson(const Json& json) {
  return json.dump(-1, ' ', false, Json::error_handler_t::replace);
}

bool IsUtf8(std::string_view text) {
  // The library's own decoder: the two differ only where it finds bad bytes.
  const Json json = text;
  return json.dump(-1, ' ', false, Json::error_handler_t::ignore) ==
         DumpJson(json);
}

}  // namespace wsc_server::config

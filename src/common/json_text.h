#ifndef WSC_SERVER_SRC_COMMON_JSON_TEXT_H_
#define WSC_SERVER_SRC_COMMON_JSON_TEXT_H_

#include <string>
#include <string_view>

#include "absl/status/statusor.h"
#include "src/common/config_error.h"

// JSON text in and out of the server. The library is built with
// JSON_NOEXCEPTION, so a failed parse or dump would abort the process; these
// fail softly instead.
namespace wsc_server::config {

// Deeper than any cfg value. The store copies and merges values recursively,
// so a much deeper one from a client would overflow the stack.
inline constexpr int kMaxDepth = 32;

// `text` as JSON; bad_json when it is not JSON or nests deeper than
// `max_depth`.
absl::StatusOr<Json> ParseJson(std::string_view text,
                               int max_depth = kMaxDepth);

// `json` as compact text. Bytes that are not UTF-8, such as request text
// quoted back, become U+FFFD.
std::string DumpJson(const Json& json);

// Whether `text` is UTF-8. Text from outside that goes into a Json must be:
// the library's plain dump() aborts on any other.
bool IsUtf8(std::string_view text);

}  // namespace wsc_server::config

#endif  // WSC_SERVER_SRC_COMMON_JSON_TEXT_H_

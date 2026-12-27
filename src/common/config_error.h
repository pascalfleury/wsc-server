#ifndef WSC_SERVER_SRC_COMMON_CONFIG_ERROR_H_
#define WSC_SERVER_SRC_COMMON_CONFIG_ERROR_H_

#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "nlohmann/json.hpp"

// Machine-readable errors of the config API (CONFIG.org, "Errors"): a
// stable code, named params, and an English message for logs.
namespace wsc_server::config {

using Json = nlohmann::json;

// Top-level error codes.
inline constexpr std::string_view kBadJson = "bad_json";
inline constexpr std::string_view kBadQuery = "bad_query";
inline constexpr std::string_view kValidationFailed = "validation_failed";
inline constexpr std::string_view kForbidden = "forbidden";
inline constexpr std::string_view kNotFound = "not_found";
inline constexpr std::string_view kReadOnly = "read_only";
inline constexpr std::string_view kStaleRevision = "stale_revision";
inline constexpr std::string_view kNoRevision = "no_revision";
inline constexpr std::string_view kTooManyStreams = "too_many_streams";
inline constexpr std::string_view kInternal = "internal";

// One rejected value.
struct ValueError {
  std::string path;     // JSON Pointer from the tree's root
  std::string code;     // a JSON Schema keyword, or a node's own code
  std::string message;  // English
  Json params = Json::object();
};

// A failed status carrying a config error; its status code follows the
// error code (InvalidArgument, Unauthenticated, NotFound,
// PermissionDenied, FailedPrecondition, ResourceExhausted, Internal).
absl::Status Error(std::string_view code, std::string_view message,
                   Json params = Json::object(),
                   const std::vector<ValueError>& details = {});

// not_found, for a path no node has.
absl::Status NotFound(std::string_view path);

// validation_failed with `details`, one per rejected value.
absl::Status ValidationFailed(const std::vector<ValueError>& details);

// The error document {"error": {...}} of a failed status. A status that was
// not made by Error() becomes code "internal" with its message.
Json ErrorDocument(const absl::Status& status);

// The error code of a failed status; "internal" when it has none.
std::string ErrorCode(const absl::Status& status);

}  // namespace wsc_server::config

#endif  // WSC_SERVER_SRC_COMMON_CONFIG_ERROR_H_

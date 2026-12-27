#include "src/common/config_error.h"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/strings/cord.h"
#include "absl/strings/str_cat.h"
#include "src/common/json_text.h"

namespace wsc_server::config {
namespace {

constexpr std::string_view kPayloadUrl = "wsc_server.config_error";

absl::StatusCode StatusCodeFor(std::string_view code) {
  if (code == kForbidden) return absl::StatusCode::kUnauthenticated;
  if (code == kNotFound) return absl::StatusCode::kNotFound;
  if (code == kReadOnly) return absl::StatusCode::kPermissionDenied;
  if (code == kStaleRevision) return absl::StatusCode::kFailedPrecondition;
  if (code == kNoRevision) return absl::StatusCode::kFailedPrecondition;
  if (code == kTooManyStreams) return absl::StatusCode::kResourceExhausted;
  if (code == kInternal) return absl::StatusCode::kInternal;
  return absl::StatusCode::kInvalidArgument;
}

// The payload: the error object without its message (the status has it).
Json Payload(const absl::Status& status) {
  const std::optional<absl::Cord> payload = status.GetPayload(kPayloadUrl);
  if (!payload) return nullptr;
  Json json = Json::parse(std::string(*payload), nullptr, false);
  return json.is_object() ? json : Json(nullptr);
}

}  // namespace

absl::Status Error(std::string_view code, std::string_view message, Json params,
                   const std::vector<ValueError>& details) {
  Json error = {{"code", code}, {"params", std::move(params)}};
  if (!details.empty()) {
    Json list = Json::array();
    for (const ValueError& d : details) {
      list.push_back({{"path", d.path},
                      {"code", d.code},
                      {"message", d.message},
                      {"params", d.params}});
    }
    error["details"] = std::move(list);
  }
  absl::Status status(StatusCodeFor(code), message);
  // Through string_view: Cord's std::string constructor has another symbol
  // name in Clang 18 than in GCC, and Clang builds link a GCC-built abseil.
  status.SetPayload(kPayloadUrl, absl::Cord(std::string_view(DumpJson(error))));
  return status;
}

absl::Status NotFound(std::string_view path) {
  return Error(kNotFound, absl::StrCat("no such path: \"", path, "\""),
               {{"path", path}});
}

absl::Status ValidationFailed(const std::vector<ValueError>& details) {
  const size_t n = details.size();
  return Error(kValidationFailed,
               n == 1 ? std::string("1 value was rejected")
                      : absl::StrCat(n, " values were rejected"),
               {{"count", n}}, details);
}

Json ErrorDocument(const absl::Status& status) {
  Json error = Payload(status);
  if (error.is_null()) {
    error = {{"code", kInternal}, {"params", Json::object()}};
  }
  error["message"] = std::string(status.message());
  return {{"error", std::move(error)}};
}

std::string ErrorCode(const absl::Status& status) {
  const Json error = Payload(status);
  const auto it = error.is_object() ? error.find("code") : error.end();
  return it != error.end() && it->is_string() ? it->get<std::string>()
                                              : std::string(kInternal);
}

}  // namespace wsc_server::config

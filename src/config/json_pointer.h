#ifndef WSC_SERVER_SRC_CONFIG_JSON_POINTER_H_
#define WSC_SERVER_SRC_CONFIG_JSON_POINTER_H_

#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"
#include "nlohmann/json.hpp"

// JSON Pointers (RFC 6901) into the config trees, whose inner nodes are all
// objects: arrays are leaf values. nlohmann's json_pointer aborts on bad
// input without exceptions, so the trees are walked here.
namespace wsc_server::config {

using Json = nlohmann::json;
using Pointer = std::vector<std::string>;  // the reference tokens

// "" is the root; otherwise each token follows a '/', with "~1" for '/' and
// "~0" for '~'. Fails on text that is not UTF-8.
absl::StatusOr<Pointer> ParsePointer(std::string_view text);
std::string FormatPointer(std::span<const std::string> tokens);

// True if `prefix` is `tokens` or one of its ancestors.
bool StartsWith(std::span<const std::string> tokens,
                std::span<const std::string> prefix);

// True if one of `a` and `b` is the other or its ancestor.
bool Related(std::span<const std::string> a, std::span<const std::string> b);

// The value at `tokens`, through object members only; null when absent.
const Json* Find(const Json& root, std::span<const std::string> tokens);

// The member at `tokens`, creating objects on the way (and replacing a
// non-object in the way).
Json& Make(Json& root, std::span<const std::string> tokens);

}  // namespace wsc_server::config

#endif  // WSC_SERVER_SRC_CONFIG_JSON_POINTER_H_

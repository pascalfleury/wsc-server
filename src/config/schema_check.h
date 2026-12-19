#ifndef WSC_SERVER_SRC_CONFIG_SCHEMA_CHECK_H_
#define WSC_SERVER_SRC_CONFIG_SCHEMA_CHECK_H_

#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "nlohmann/json.hpp"
#include "src/common/config_error.h"
#include "src/config/json_pointer.h"

namespace wsc_server::config {

// Checks `value` against `schema` with the JSON Schema keywords the config
// nodes use: type, enum, minimum, maximum, minLength, maxLength, pattern,
// properties, required, additionalProperties (false only) and items. Other
// keywords (description, x-restart, ...) are ignored. Returns one ValueError
// per broken rule, its code the keyword; `path` is the value's JSON Pointer.
std::vector<ValueError> CheckSchema(const Json& schema, const Json& value,
                                    std::string_view path);

// The schema of a tree made of nodes, each with its schema at its path: a
// closed object at the root and on the way to each node.
Json TreeSchema(const std::vector<std::pair<Pointer, Json>>& nodes);

// The schema of the value at `tokens`, through "properties" or an
// "additionalProperties" schema; null when the schema does not say.
const Json* SubSchema(const Json& schema, std::span<const std::string> tokens);

}  // namespace wsc_server::config

#endif  // WSC_SERVER_SRC_CONFIG_SCHEMA_CHECK_H_

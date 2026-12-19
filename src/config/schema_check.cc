#include "src/config/schema_check.h"

#include <cstddef>
#include <cstdint>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "src/config/json_pointer.h"

namespace wsc_server::config {
namespace {

bool HasType(const Json& value, std::string_view type) {
  if (type == "object") return value.is_object();
  if (type == "array") return value.is_array();
  if (type == "string") return value.is_string();
  if (type == "integer") return value.is_number_integer();
  if (type == "number") return value.is_number();
  if (type == "boolean") return value.is_boolean();
  if (type == "null") return value.is_null();
  return false;
}

// JSON Schema counts characters: UTF-8 code points, not bytes.
size_t CodePoints(const std::string& text) {
  size_t n = 0;
  for (const char c : text) n += (static_cast<unsigned char>(c) & 0xC0) != 0x80;
  return n;
}

class Checker {
 public:
  void Check(const Json& schema, const Json& value, const std::string& path) {
    if (!schema.is_object()) return;
    if (!CheckType(schema, value, path)) return;  // the rest assume the type
    if (const auto it = schema.find("enum");
        it != schema.end() && it->is_array()) {
      bool found = false;
      for (const Json& allowed : *it) found = found || allowed == value;
      if (!found) {
        Add(path, "enum",
            absl::StrCat(value.dump(), " is not one of ", Joined(*it)),
            {{"value", value}, {"allowed", *it}});
      }
    }
    if (value.is_number()) CheckRange(schema, value, path);
    if (value.is_string()) CheckLength(schema, value, path);
    if (value.is_object()) CheckObject(schema, value, path);
    if (value.is_array()) {
      if (const auto items = schema.find("items"); items != schema.end()) {
        for (size_t i = 0; i < value.size(); ++i) {
          Check(*items, value[i], absl::StrCat(path, "/", i));
        }
      }
    }
  }

  std::vector<ValueError> TakeErrors() { return std::move(errors_); }

 private:
  static std::string Joined(const Json& list) {
    std::vector<std::string> parts;
    for (const Json& item : list) {
      parts.push_back(item.is_string() ? item.get<std::string>() : item.dump());
    }
    return absl::StrJoin(parts, ", ");
  }

  bool CheckType(const Json& schema, const Json& value,
                 const std::string& path) {
    const auto it = schema.find("type");
    if (it == schema.end()) return true;
    Json types = it->is_array() ? *it : Json::array({*it});
    for (const Json& type : types) {
      if (type.is_string() && HasType(value, type.get<std::string>())) {
        return true;
      }
    }
    Add(path, "type",
        absl::StrCat(value.dump(), " is not of type ", Joined(types)),
        {{"value", value}, {"expected", types}});
    return false;
  }

  void CheckRange(const Json& schema, const Json& value,
                  const std::string& path) {
    const double v = value.get<double>();
    if (const auto it = schema.find("minimum");
        it != schema.end() && it->is_number() && v < it->get<double>()) {
      Add(path, "minimum", absl::StrCat(value.dump(), " is below ", it->dump()),
          {{"value", value}, {"limit", *it}});
    }
    if (const auto it = schema.find("maximum");
        it != schema.end() && it->is_number() && v > it->get<double>()) {
      Add(path, "maximum", absl::StrCat(value.dump(), " is above ", it->dump()),
          {{"value", value}, {"limit", *it}});
    }
  }

  void CheckLength(const Json& schema, const Json& value,
                   const std::string& path) {
    // Signed: a schema built in C++ stores small numbers as signed integers.
    const auto length =
        static_cast<int64_t>(CodePoints(value.get<std::string>()));
    if (const auto it = schema.find("minLength"); it != schema.end() &&
                                                  it->is_number_integer() &&
                                                  length < it->get<int64_t>()) {
      Add(path, "minLength",
          absl::StrCat("shorter than ", it->dump(), " characters"),
          {{"value", value}, {"limit", *it}});
    }
    if (const auto it = schema.find("maxLength"); it != schema.end() &&
                                                  it->is_number_integer() &&
                                                  length > it->get<int64_t>()) {
      Add(path, "maxLength",
          absl::StrCat("longer than ", it->dump(), " characters"),
          {{"value", value}, {"limit", *it}});
    }
    // The schemas are the server's own, so each pattern compiles.
    if (const auto it = schema.find("pattern");
        it != schema.end() && it->is_string() &&
        !std::regex_search(value.get<std::string>(),
                           std::regex(it->get<std::string>()))) {
      Add(path, "pattern", absl::StrCat("does not match ", it->dump()),
          {{"value", value}, {"pattern", *it}});
    }
  }

  void CheckObject(const Json& schema, const Json& value,
                   const std::string& path) {
    const auto properties = schema.find("properties");
    const bool has_properties =
        properties != schema.end() && properties->is_object();
    if (const auto it = schema.find("required");
        it != schema.end() && it->is_array()) {
      for (const Json& key : *it) {
        if (key.is_string() && !value.contains(key.get<std::string>())) {
          Add(path, "required", absl::StrCat(key.dump(), " is missing"),
              {{"key", key}});
        }
      }
    }
    const auto additional = schema.find("additionalProperties");
    const bool closed = additional != schema.end() &&
                        additional->is_boolean() && !additional->get<bool>();
    for (const auto& [key, member] : value.items()) {
      const std::string member_path =
          absl::StrCat(path, FormatPointer(std::vector<std::string>{key}));
      if (has_properties) {
        if (const auto it = properties->find(key); it != properties->end()) {
          Check(*it, member, member_path);
          continue;
        }
      }
      if (closed) {
        Add(path, "additionalProperties",
            absl::StrCat("\"", key, "\" is not a known key"), {{"key", key}});
      } else if (additional != schema.end() && additional->is_object()) {
        Check(*additional, member, member_path);
      }
    }
  }

  void Add(const std::string& path, std::string_view code, std::string message,
           Json params) {
    errors_.push_back({.path = path,
                       .code = std::string(code),
                       .message = std::move(message),
                       .params = std::move(params)});
  }

  std::vector<ValueError> errors_;
};

Json ClosedObject() {
  return {{"type", "object"},
          {"properties", Json::object()},
          {"additionalProperties", false}};
}

}  // namespace

Json TreeSchema(const std::vector<std::pair<Pointer, Json>>& nodes) {
  Json root = ClosedObject();
  for (const auto& [path, schema] : nodes) {
    Json* node = &root;
    for (size_t i = 0; i < path.size(); ++i) {
      Json& child = (*node)["properties"][path[i]];
      if (i + 1 == path.size()) {
        child = schema;
      } else if (child.is_null()) {
        child = ClosedObject();
      }
      node = &child;
    }
    if (path.empty()) root = schema;
  }
  return root;
}

const Json* SubSchema(const Json& schema, std::span<const std::string> tokens) {
  const Json* node = &schema;
  for (const std::string& token : tokens) {
    const Json* properties =
        Find(*node, std::vector<std::string>{"properties"});
    const Json* named = properties != nullptr
                            ? Find(*properties, std::span(&token, 1))
                            : nullptr;
    if (named == nullptr) {  // a collection's member
      const auto additional = node->find("additionalProperties");
      if (additional == node->end() || !additional->is_object()) {
        return nullptr;
      }
      named = &*additional;
    }
    node = named;
  }
  return node;
}

std::vector<ValueError> CheckSchema(const Json& schema, const Json& value,
                                    std::string_view path) {
  Checker checker;
  checker.Check(schema, value, std::string(path));
  return checker.TakeErrors();
}

}  // namespace wsc_server::config

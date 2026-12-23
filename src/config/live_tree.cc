#include "src/config/live_tree.h"

#include <algorithm>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "src/common/config_error.h"
#include "src/config/schema_check.h"

namespace wsc_server::config {
absl::Status LiveTree::Register(Node node) {
  absl::StatusOr<Pointer> path = ParsePointer(node.path);
  if (!path.ok()) return path.status();
  const absl::MutexLock lock(mutex_);
  for (const Entry& other : entries_) {
    if (Related(*path, other.path)) {
      return absl::InvalidArgumentError(
          absl::StrCat("node ", node.path, " overlaps ", other.node.path));
    }
  }
  entries_.push_back({.node = std::move(node), .path = *std::move(path)});
  return absl::OkStatus();
}

void LiveTree::Unregister(std::string_view path) {
  const absl::MutexLock lock(mutex_);
  std::erase_if(entries_,
                [path](const Entry& entry) { return entry.node.path == path; });
}

absl::StatusOr<Json> LiveTree::Get(std::string_view path) const {
  const absl::StatusOr<Pointer> tokens = ParsePointer(path);
  if (!tokens.ok()) return NotFound(path);
  const absl::ReaderMutexLock lock(mutex_);
  Json tree = Json::object();
  for (const Entry& entry : entries_) {
    if (Related(entry.path, *tokens)) Make(tree, entry.path) = entry.node.get();
  }
  if (const Json* value = Find(tree, *tokens)) return *value;
  return NotFound(path);
}

std::vector<std::pair<std::string, std::optional<Json>>> LiveTree::Values(
    bool slow) const {
  const absl::ReaderMutexLock lock(mutex_);
  std::vector<std::pair<std::string, std::optional<Json>>> values;
  values.reserve(entries_.size());
  for (const Entry& entry : entries_) {
    std::optional<Json> value;
    if (slow || !entry.node.slow) value = entry.node.get();
    values.emplace_back(entry.node.path, std::move(value));
  }
  return values;
}

absl::Status LiveTree::Patch(std::string_view path, const Json& patch) const {
  absl::StatusOr<Pointer> tokens = ParsePointer(path);
  if (!tokens.ok()) return NotFound(path);
  const absl::ReaderMutexLock lock(mutex_);
  std::vector<std::pair<const Node*, Json>> parts;
  for (const Entry& entry : entries_) {
    if (StartsWith(*tokens, entry.path)) {  // at or below the node
      Json part = patch;
      for (size_t i = tokens->size(); i > entry.path.size(); --i) {
        part = Json({{(*tokens)[i - 1], std::move(part)}});
      }
      parts.emplace_back(&entry.node, std::move(part));
    } else if (StartsWith(entry.path, *tokens)) {  // the node is below
      const std::span<const std::string> below =
          std::span(entry.path).subspan(tokens->size());
      if (const Json* part = Find(patch, below)) {
        parts.emplace_back(&entry.node, *part);
      }
    }
  }
  std::vector<ValueError> errors;
  CheckKeys(*tokens, patch, errors);
  if (!errors.empty()) return ValidationFailed(errors);
  if (parts.empty()) return NotFound(path);
  for (const auto& [node, part] : parts) {
    if (!node->patch) {
      return Error(kReadOnly, absl::StrCat(node->path, " is read-only"),
                   {{"path", node->path}});
    }
  }
  for (const auto& [node, part] : parts) {
    if (!node->check) continue;
    if (absl::Status status = node->check(part); !status.ok()) return status;
  }
  absl::Status result = absl::OkStatus();
  for (const auto& [node, part] : parts) result.Update(node->patch(part));
  return result;
}

void LiveTree::CheckKeys(Pointer& at, const Json& patch,
                         std::vector<ValueError>& errors) const {
  bool reaches = false;
  for (const Entry& entry : entries_) {
    if (StartsWith(at, entry.path)) return;  // the node's handler decides
    reaches = reaches || StartsWith(entry.path, at);
  }
  if (!reaches) return;  // not_found, unless a sibling reaches a node
  if (!patch.is_object()) {
    errors.push_back({.path = FormatPointer(at),
                      .code = "type",
                      .message = "a patch above the nodes must be an object",
                      .params = {{"expected", Json::array({"object"})}}});
    return;
  }
  for (const auto& [key, member] : patch.items()) {
    at.push_back(key);
    const bool known = std::ranges::any_of(
        entries_, [&at](const Entry& e) { return Related(at, e.path); });
    if (known) {
      CheckKeys(at, member, errors);
    } else {
      at.pop_back();
      errors.push_back(
          {.path = FormatPointer(at),
           .code = "additionalProperties",
           .message = absl::StrCat("\"", key, "\" reaches no state node"),
           .params = {{"key", key}}});
      continue;
    }
    at.pop_back();
  }
}

absl::StatusOr<Json> LiveTree::Schema(std::string_view path) const {
  const absl::StatusOr<Pointer> tokens = ParsePointer(path);
  if (!tokens.ok()) return NotFound(path);
  const absl::ReaderMutexLock lock(mutex_);
  std::vector<std::pair<Pointer, Json>> schemas;
  schemas.reserve(entries_.size());
  for (const Entry& entry : entries_) {
    schemas.emplace_back(entry.path, entry.node.schema);
  }
  const Json tree = TreeSchema(schemas);
  if (const Json* schema = SubSchema(tree, *tokens)) return *schema;
  return NotFound(path);
}

LiveNodes::~LiveNodes() {
  for (const std::string& path : paths_) tree_.Unregister(path);
}

absl::Status LiveNodes::Register(LiveTree::Node node) {
  std::string path = node.path;
  absl::Status status = tree_.Register(std::move(node));
  if (status.ok()) paths_.push_back(std::move(path));
  return status;
}

}  // namespace wsc_server::config

#include "src/config/live_tree.h"

#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "src/config/config_error.h"
#include "src/config/schema_check.h"

namespace wsc_server::config {
namespace {

absl::Status NotFound(std::string_view path) {
  return Error(kNotFound, absl::StrCat("no such path: \"", path, "\""),
               {{"path", path}});
}

}  // namespace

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

std::vector<std::pair<std::string, Json>> LiveTree::Values() const {
  const absl::ReaderMutexLock lock(mutex_);
  std::vector<std::pair<std::string, Json>> values;
  values.reserve(entries_.size());
  for (const Entry& entry : entries_) {
    values.emplace_back(entry.node.path, entry.node.get());
  }
  return values;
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

}  // namespace wsc_server::config

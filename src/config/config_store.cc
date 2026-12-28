#include "src/config/config_store.h"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/random/random.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "src/common/config_error.h"
#include "src/config/json_pointer.h"
#include "src/config/merge_patch.h"
#include "src/config/schema_check.h"
#include "src/core/atomic_file.h"

namespace wsc_server::config {
namespace {

// Removes members whose value is an empty object: in merge-patch terms
// they set nothing, and the stored layer stays minimal.
void Prune(Json& tree) {
  if (!tree.is_object()) return;
  for (auto it = tree.begin(); it != tree.end();) {
    Prune(*it);
    if (it->is_object() && it->empty()) {
      it = tree.erase(it);
    } else {
      ++it;
    }
  }
}

// Applies `patch` as a JSON Merge Patch to the member of `tree` at `path`.
void MergeAt(Json& tree, const Pointer& path, const Json& patch) {
  if (path.empty()) {
    tree.merge_patch(patch);
    if (!tree.is_object()) tree = Json::object();
    return;
  }
  Json& parent = Make(tree, std::span(path).first(path.size() - 1));
  if (!parent.is_object()) parent = Json::object();
  if (patch.is_null()) {
    parent.erase(path.back());
  } else if (patch.is_object()) {
    Json& target = parent[path.back()];
    if (!target.is_object()) target = Json::object();
    target.merge_patch(patch);
  } else {
    parent[path.back()] = patch;
  }
}

absl::StatusOr<std::string> ReadFile(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  if (!in) {
    return absl::DataLossError(
        absl::StrCat("cannot read \"", file.string(), "\""));
  }
  return std::move(text).str();
}

// Copies `file` to "<file>.bak", in place of an earlier copy.
absl::Status BackUp(const std::filesystem::path& file) {
  const absl::StatusOr<std::string> text = ReadFile(file);
  if (!text.ok()) return text.status();
  std::filesystem::path copy = file;
  copy += ".bak";
  LOG(WARNING) << "the config with the dropped values is kept in \""
               << copy.string() << "\"";
  return WriteFileAtomically(copy, *text);
}

// x-restart-api implies x-restart.
bool RestartOnly(const Json& schema) {
  return schema.is_object() && (schema.value("x-restart", false) ||
                                schema.value("x-restart-api", false));
}

uint64_t FirstRevision() {
  // Room to count up below 2^53, where JavaScript's integers end.
  constexpr uint64_t kMax = uint64_t{1} << 48;
  absl::BitGen gen;
  return absl::Uniform<uint64_t>(absl::IntervalClosed, gen, 1, kMax);
}

// Gives the keys of `value` and of the objects in it their new names. A value
// that already has the new name wins.
void Rename(Json& value, const std::map<std::string, std::string>& renamed) {
  if (!value.is_object()) return;
  for (const auto& [from, to] : renamed) {
    const auto old = value.find(from);
    if (old == value.end()) continue;
    Json moved = std::move(*old);
    value.erase(old);
    value.emplace(to, std::move(moved));
  }
  for (auto& [key, member] : value.items()) Rename(member, renamed);
}

}  // namespace

absl::StatusOr<std::unique_ptr<ConfigStore>> ConfigStore::Open(
    std::filesystem::path file,
    const std::map<std::string, std::string>& renamed) {
  Json stored = Json::object();
  std::error_code ec;
  if (std::filesystem::exists(file, ec)) {
    const absl::StatusOr<std::string> text = ReadFile(file);
    if (!text.ok()) return text.status();
    stored = Json::parse(*text, nullptr, false);
    if (!stored.is_object()) {
      return absl::DataLossError(absl::StrCat(
          "\"", file.string(), "\" is not a JSON object; fix or remove it"));
    }
  } else if (ec) {
    return absl::UnavailableError(
        absl::StrCat("cannot access \"", file.string(), "\": ", ec.message()));
  }
  // A null means "not set", as in a patch: merging drops it.
  Json clean = Json::object();
  clean.merge_patch(stored);
  stored = std::move(clean);
  Prune(stored);
  Rename(stored, renamed);
  return std::unique_ptr<ConfigStore>(
      new ConfigStore(std::move(file), std::move(stored), FirstRevision()));
}

Json ConfigStore::Effective(const Node& node, const Json& stored) {
  Json effective = node.config.defaults;
  effective.merge_patch(node.flags);
  if (const Json* subtree = Find(stored, node.path)) {
    effective.merge_patch(*subtree);
  }
  return effective;
}

std::vector<ValueError> ConfigStore::Validate(const Node& node,
                                              const Json& effective) {
  std::vector<ValueError> errors =
      CheckSchema(node.config.schema, effective, node.config.path);
  if (errors.empty() && node.config.check) {
    errors = node.config.check(effective);
  }
  return errors;
}

absl::Status ConfigStore::Register(ConfigNode config, Json flags) {
  absl::StatusOr<Pointer> path = ParsePointer(config.path);
  if (!path.ok()) return path.status();
  const absl::MutexLock commit(commit_);
  const absl::MutexLock lock(mutex_);
  for (const Node& other : nodes_) {
    if (Related(*path, other.path)) {
      return absl::InvalidArgumentError(absl::StrCat(
          "config node ", config.path, " overlaps ", other.config.path));
    }
  }
  if (const std::vector<std::string> faults =
          SchemaFaults(config.schema, config.path);
      !faults.empty()) {
    return absl::InvalidArgumentError(absl::StrCat(
        "config node ", config.path, ": ", absl::StrJoin(faults, "; ")));
  }
  if (flags.is_null()) flags = Json::object();
  Node node{.config = std::move(config), .path = *path, .flags = flags};

  Json base = node.config.defaults;
  base.merge_patch(node.flags);
  if (std::vector<ValueError> errors = Validate(node, base); !errors.empty()) {
    return ValidationFailed(errors);
  }
  for (const std::string& key : node.config.retired) {
    Pointer at = node.path;
    at.push_back(key);
    if (Find(stored_, at) == nullptr) continue;
    LOG(WARNING) << "stored config " << FormatPointer(at)
                 << " is no longer used";
    MergeAt(stored_, at, nullptr);
    Prune(stored_);
  }
  Json effective = Effective(node, stored_);
  if (std::vector<ValueError> errors = Validate(node, effective);
      !errors.empty()) {
    for (const ValueError& e : errors) {
      LOG(WARNING) << "stored config " << e.path << ": " << e.message;
    }
    LOG(WARNING) << "dropping the stored values of " << node.config.path;
    dropped_ = true;
    MergeAt(stored_, node.path, nullptr);
    Prune(stored_);
    effective = std::move(base);
  }

  if (const auto properties = node.config.schema.find("properties");
      properties != node.config.schema.end() && properties->is_object()) {
    for (const auto& [key, schema] : properties->items()) {
      if (!RestartOnly(schema)) continue;
      const auto value = effective.find(key);
      restart_values_.push_back(
          {.path = absl::StrCat(node.config.path,
                                FormatPointer(std::vector<std::string>{key})),
           .running = value != effective.end() ? *value : Json(nullptr),
           .api = schema.value("x-restart-api", false)});
    }
  }
  if (RestartOnly(node.config.schema)) {  // a collection: the whole subtree
    restart_values_.push_back(
        {.path = node.config.path,
         .running = effective,
         .api = node.config.schema.value("x-restart-api", false)});
  }
  nodes_.push_back(std::move(node));
  return absl::OkStatus();
}

Json ConfigStore::Tree(Layer layer) const {
  Json tree = Json::object();
  for (const Node& node : nodes_) {
    switch (layer) {
      case Layer::kEffective:
        Make(tree, node.path) = Effective(node, stored_);
        break;
      case Layer::kDefaults:
        Make(tree, node.path) = node.config.defaults;
        break;
      case Layer::kFlags:
        if (!node.flags.empty()) Make(tree, node.path) = node.flags;
        break;
      case Layer::kStored:
        if (const Json* subtree = Find(stored_, node.path)) {
          Make(tree, node.path) = *subtree;
        }
        break;
    }
  }
  return tree;
}

bool ConfigStore::Known(const Pointer& path) const {
  if (path.empty()) return true;
  for (const Node& node : nodes_) {
    if (Related(node.path, path)) return true;
  }
  return false;
}

absl::StatusOr<Json> ConfigStore::Get(std::string_view path,
                                      Layer layer) const {
  const absl::StatusOr<Pointer> tokens = ParsePointer(path);
  const absl::MutexLock lock(mutex_);
  if (!tokens.ok() || !Known(*tokens)) return NotFound(path);
  const Json tree = Tree(layer);
  if (const Json* value = Find(tree, *tokens)) return *value;
  if (layer == Layer::kStored || layer == Layer::kFlags) return nullptr;
  return NotFound(path);
}

void ConfigStore::CheckKeys(Pointer& path, const Json& patch,
                            std::vector<ValueError>& errors) const {
  for (const Node& node : nodes_) {
    if (StartsWith(path, node.path)) return;  // the node's schema decides
  }
  if (patch.is_null()) return;  // resets everything below
  if (!patch.is_object()) {
    errors.push_back(
        {.path = FormatPointer(path),
         .code = "type",
         .message = absl::StrCat(patch.dump(), " is not of type object"),
         .params = {{"value", patch}, {"expected", Json::array({"object"})}}});
    return;
  }
  for (const auto& [key, member] : patch.items()) {
    path.push_back(key);
    if (Known(path)) {
      CheckKeys(path, member, errors);
      path.pop_back();
      continue;
    }
    path.pop_back();
    errors.push_back(
        {.path = FormatPointer(path),
         .code = "additionalProperties",
         .message = absl::StrCat("\"", key, "\" is not a known key"),
         .params = {{"key", key}}});
  }
}

absl::StatusOr<std::optional<Json>> ConfigStore::Plan(
    std::string_view path, const Json& patch, std::optional<uint64_t> if_match,
    std::vector<Changed>& changed) const {
  const absl::MutexLock lock(mutex_);
  if (if_match && *if_match != revision_) {
    return Error(kStaleRevision,
                 absl::StrCat("revision ", *if_match, " is stale; it is now ",
                              revision_),
                 {{"expected", *if_match}, {"actual", revision_}});
  }
  absl::StatusOr<Pointer> tokens = ParsePointer(path);
  if (!tokens.ok() || !Known(*tokens)) return NotFound(path);

  std::vector<ValueError> errors;
  CheckKeys(*tokens, patch, errors);
  if (!errors.empty()) return ValidationFailed(errors);

  Json stored = stored_;
  MergeAt(stored, *tokens, patch);
  Prune(stored);
  if (stored == stored_) return std::nullopt;

  for (const Node& node : nodes_) {
    Json before = Effective(node, stored_);
    Json after = Effective(node, stored);
    const Json* old_stored = Find(stored_, node.path);
    const Json* new_stored = Find(stored, node.path);
    const bool stored_changed =
        (old_stored == nullptr) != (new_stored == nullptr) ||
        (old_stored != nullptr && *old_stored != *new_stored);
    if (before == after && !stored_changed) continue;
    std::vector<ValueError> node_errors = Validate(node, after);
    errors.insert(errors.end(), std::make_move_iterator(node_errors.begin()),
                  std::make_move_iterator(node_errors.end()));
    changed.push_back({.path = node.config.path,
                       .apply = node.config.apply,
                       .before = std::move(before),
                       .after = std::move(after)});
  }
  if (!errors.empty()) return ValidationFailed(errors);
  return stored;
}

absl::StatusOr<uint64_t> ConfigStore::Patch(std::string_view path,
                                            const Json& patch,
                                            std::optional<uint64_t> if_match) {
  const absl::MutexLock commit(commit_);
  std::vector<Changed> changed;
  absl::StatusOr<std::optional<Json>> plan =
      Plan(path, patch, if_match, changed);
  if (!plan.ok()) return plan.status();
  std::optional<Json> stored = *std::move(plan);
  if (!stored) return revision();

  absl::Status saved = dropped_ ? BackUp(file_) : absl::OkStatus();
  if (saved.ok()) saved = WriteFileAtomically(file_, stored->dump(2) + "\n");
  if (!saved.ok()) {
    LOG(ERROR) << "config not saved: " << saved;
    return Error(kInternal, "the configuration could not be saved");
  }
  dropped_ = false;
  uint64_t revision = 0;
  {
    const absl::MutexLock lock(mutex_);
    stored_ = *std::move(stored);
    revision = ++revision_;
  }
  for (const Changed& c : changed) {
    if (c.before != c.after && c.apply) c.apply(c.after);
  }
  for (const Changed& c : changed) {
    const Change change{.path = c.path,
                        .patch = MergeDiff(c.before, c.after),
                        .revision = revision};
    for (const auto& [id, listener] : listeners_) listener(change);
  }
  return revision;
}

Json ConfigStore::PendingRestart() const {
  const absl::MutexLock lock(mutex_);
  const Json tree = Tree(Layer::kEffective);
  Json pending = Json::array();
  for (const RestartValue& value : restart_values_) {
    const absl::StatusOr<Pointer> tokens = ParsePointer(value.path);
    const Json* saved = tokens.ok() ? Find(tree, *tokens) : nullptr;
    const Json current = saved != nullptr ? *saved : Json(nullptr);
    if (current != value.running) {
      pending.push_back({{"path", value.path},
                         {"saved", current},
                         {"running", value.running},
                         {"api", value.api}});
    }
  }
  return pending;
}

void ConfigStore::SetRunning(const Json& cfg) {
  const absl::MutexLock lock(mutex_);
  for (RestartValue& value : restart_values_) {
    const absl::StatusOr<Pointer> tokens = ParsePointer(value.path);
    const Json* running = tokens.ok() ? Find(cfg, *tokens) : nullptr;
    value.running = running != nullptr ? *running : Json(nullptr);
  }
}

int ConfigStore::OnChange(std::function<void(const Change&)> listener) {
  const absl::MutexLock commit(commit_);
  listeners_.emplace(next_listener_, std::move(listener));
  return next_listener_++;
}

void ConfigStore::RemoveOnChange(int id) {
  const absl::MutexLock commit(commit_);
  listeners_.erase(id);
}

uint64_t ConfigStore::revision() const {
  const absl::MutexLock lock(mutex_);
  return revision_;
}

absl::StatusOr<Json> ConfigStore::Schema(std::string_view path) const {
  const absl::StatusOr<Pointer> tokens = ParsePointer(path);
  const absl::MutexLock lock(mutex_);
  if (!tokens.ok() || !Known(*tokens)) return NotFound(path);
  std::vector<std::pair<Pointer, Json>> schemas;
  schemas.reserve(nodes_.size());
  for (const Node& node : nodes_) {
    schemas.emplace_back(node.path, node.config.schema);
  }
  const Json tree = TreeSchema(schemas);
  if (const Json* schema = SubSchema(tree, *tokens)) return *schema;
  return NotFound(path);
}

}  // namespace wsc_server::config

#ifndef WSC_SERVER_SRC_CONFIG_CONFIG_STORE_H_
#define WSC_SERVER_SRC_CONFIG_CONFIG_STORE_H_

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "nlohmann/json.hpp"
#include "src/common/config_error.h"
#include "src/config/json_pointer.h"

namespace wsc_server::config {

// A component's part of the cfg tree (CONFIG.org, "Nodes").
struct ConfigNode {
  std::string path;  // JSON Pointer of the subtree the node owns
  // JSON Schema of the subtree. A property with "x-restart": true applies
  // at the next restart only; "x-restart-api": true also restarts the JSON
  // API (CONFIG.org, "Restart").
  Json schema;
  Json defaults;  // the subtree's built-in values
  // Rules the schema cannot express, on a proposed effective subtree; error
  // paths start at the tree's root. Optional.
  std::function<std::vector<ValueError>(const Json& subtree)> check;
  // Called after a commit that changed the subtree, with the new effective
  // subtree, on the thread that patched. Optional.
  std::function<void(const Json& subtree)> apply;
  // Keys of the subtree that earlier versions had: left out of the stored
  // values, where they would break the schema.
  std::vector<std::string> retired = {};
};

// The cfg tree: per node, the defaults, the values the command line set
// (flags) and the values the operator stored through the API, in rising
// precedence. The stored layer is saved to a JSON file. Thread-safe; the
// nodes' apply and the change listeners run one commit after the other; they
// may read the store, but not change it.
class ConfigStore {
 public:
  enum class Layer : uint8_t { kEffective, kStored, kFlags, kDefaults };

  // One committed change of a node's effective subtree: `patch` is a JSON
  // Merge Patch at `path` from the old subtree to the new one.
  struct Change {
    std::string path;
    Json patch;
    uint64_t revision;
  };

  // Reads the stored layer from `file`; a missing file is an empty layer.
  // A file that is not a JSON object is an error: it is never overwritten.
  // `renamed`: keys that earlier versions had, and what they are called now,
  // wherever in the file they are.
  static absl::StatusOr<std::unique_ptr<ConfigStore>> Open(
      std::filesystem::path file,
      const std::map<std::string, std::string>& renamed = {});

  // Adds a node, with `flags` the values the command line set in its
  // subtree (an object with only those keys). Fails when the path overlaps
  // another node's, the schema has faults (SchemaFaults), or the defaults
  // and flags break the schema. A stored
  // subtree that breaks the schema is dropped, with a warning; the file is
  // copied to "<file>.bak" before a change writes it without them.
  absl::Status Register(ConfigNode node, Json flags = Json::object())
      ABSL_LOCKS_EXCLUDED(commit_, mutex_);

  // The value at `path` in `layer`: null where a sparse layer (stored,
  // flags) sets nothing. not_found when `path` is not in the tree.
  absl::StatusOr<Json> Get(std::string_view path,
                           Layer layer = Layer::kEffective) const
      ABSL_LOCKS_EXCLUDED(mutex_);

  // The JSON Schema of the value at `path`; not_found when it has none.
  absl::StatusOr<Json> Schema(std::string_view path) const
      ABSL_LOCKS_EXCLUDED(mutex_);

  // Applies a JSON Merge Patch to the stored layer at `path`, all or
  // nothing: each changed node's subtree must pass its schema and check,
  // and the file must be written. With `if_match`, fails with
  // stale_revision unless it is the current revision. Returns the new
  // revision, which grows only when something changed.
  absl::StatusOr<uint64_t> Patch(std::string_view path, const Json& patch,
                                 std::optional<uint64_t> if_match = {})
      ABSL_LOCKS_EXCLUDED(commit_, mutex_);

  // Starts anywhere, never at 0: a revision of an earlier process is stale.
  [[nodiscard]] uint64_t revision() const ABSL_LOCKS_EXCLUDED(mutex_);

  // The x-restart values whose effective value differs from the one the
  // server runs with: [{"path", "saved", "running", "api"}], "api" true
  // for x-restart-api values (the JSON API restarts to apply them). A node
  // whose own schema says x-restart is one value at its path.
  [[nodiscard]] Json PendingRestart() const ABSL_LOCKS_EXCLUDED(mutex_);

  // Records `cfg`, an effective tree, as what the server runs with: from
  // registration until the first call, the effective values then.
  void SetRunning(const Json& cfg) ABSL_LOCKS_EXCLUDED(mutex_);

  // Called with each committed change, after the nodes' apply. Returns the
  // id that RemoveOnChange() takes.
  int OnChange(std::function<void(const Change&)> listener)
      ABSL_LOCKS_EXCLUDED(commit_);
  // Returns once the listener no longer runs.
  void RemoveOnChange(int id) ABSL_LOCKS_EXCLUDED(commit_);

 private:
  struct Node {
    ConfigNode config;
    Pointer path;
    Json flags;
  };
  // A node's effective subtree before and after a patch.
  struct Changed {
    std::string path;
    std::function<void(const Json&)> apply;
    Json before;
    Json after;
  };
  struct RestartValue {
    std::string path;
    Json running;  // null when unset
    bool api = false;
  };

  ConfigStore(std::filesystem::path file, Json stored, uint64_t revision)
      : file_(std::move(file)),
        stored_(std::move(stored)),
        revision_(revision) {}

  // defaults, then flags, then `stored`'s subtree.
  static Json Effective(const Node& node, const Json& stored);
  static std::vector<ValueError> Validate(const Node& node,
                                          const Json& effective);
  // The tree with every node's subtree of `layer` in place.
  [[nodiscard]] Json Tree(Layer layer) const
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_);
  // True when `path` is the root, an ancestor of a node, or inside one.
  [[nodiscard]] bool Known(const Pointer& path) const
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_);
  // Keys of `patch` at `path` that lead to no node.
  void CheckKeys(Pointer& path, const Json& patch,
                 std::vector<ValueError>& errors) const
      ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_);

  // The stored layer with `patch` at `path`, and what that changes; nullopt
  // when it changes nothing. Fails as Patch() does.
  absl::StatusOr<std::optional<Json>> Plan(std::string_view path,
                                           const Json& patch,
                                           std::optional<uint64_t> if_match,
                                           std::vector<Changed>& changed) const
      ABSL_LOCKS_EXCLUDED(mutex_);

  const std::filesystem::path file_;
  // Held by a change until everybody was told: changes reach the file and the
  // listeners in order, and readers do not wait for the disk.
  absl::Mutex commit_ ABSL_ACQUIRED_BEFORE(mutex_);
  mutable absl::Mutex mutex_;
  Json stored_ ABSL_GUARDED_BY(mutex_);
  std::vector<Node> nodes_ ABSL_GUARDED_BY(mutex_);
  std::vector<RestartValue> restart_values_ ABSL_GUARDED_BY(mutex_);
  std::map<int, std::function<void(const Change&)>> listeners_
      ABSL_GUARDED_BY(commit_);
  int next_listener_ ABSL_GUARDED_BY(commit_) = 0;
  // The file holds values that Register() dropped.
  bool dropped_ ABSL_GUARDED_BY(commit_) = false;
  uint64_t revision_ ABSL_GUARDED_BY(mutex_);
};

}  // namespace wsc_server::config

#endif  // WSC_SERVER_SRC_CONFIG_CONFIG_STORE_H_

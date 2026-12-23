#ifndef WSC_SERVER_SRC_CONFIG_LIVE_TREE_H_
#define WSC_SERVER_SRC_CONFIG_LIVE_TREE_H_

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "nlohmann/json.hpp"
#include "src/common/config_error.h"
#include "src/config/json_pointer.h"

namespace wsc_server::config {

// The state or info tree: each node's subtree is read from its owner when
// asked (CONFIG.org, "Nodes"). Thread-safe: getters run under a reader
// lock, so Unregister returns only once no Get still calls the node, and a
// getter must not call Register or Unregister.
class LiveTree {
 public:
  struct Node {
    std::string path;  // JSON Pointer of the subtree the node owns
    Json schema;
    std::function<Json()> get;  // thread-safe
    // state only: applies a merge patch of the node's subtree; thread-safe.
    // Null: the node is read-only.
    std::function<absl::Status(const Json& patch)> patch = nullptr;
    // Whether `patch` may be given that patch. Null: always.
    std::function<absl::Status(const Json& patch)> check = nullptr;
    // Its value is large and changes all the time: who follows the tree
    // reads it less often.
    bool slow = false;
  };

  // Fails when the path overlaps another node's.
  absl::Status Register(Node node) ABSL_LOCKS_EXCLUDED(mutex_);

  // Removes the node at exactly `path`, if any, once no Get uses it: its
  // owner may then be destroyed.
  void Unregister(std::string_view path) ABSL_LOCKS_EXCLUDED(mutex_);

  // The value at `path`, asking only the nodes at, above or below it;
  // not_found when `path` is not in the tree.
  [[nodiscard]] absl::StatusOr<Json> Get(std::string_view path) const
      ABSL_LOCKS_EXCLUDED(mutex_);

  // Each node's path and current value; without `slow`, no value for the
  // slow nodes.
  [[nodiscard]] std::vector<std::pair<std::string, std::optional<Json>>> Values(
      bool slow) const ABSL_LOCKS_EXCLUDED(mutex_);

  // Hands `patch`, a merge patch of the value at `path`, to the nodes it
  // reaches, each its own part rooted at the node's path. Fails with
  // not_found when it reaches no node, validation_failed for keys that
  // reach none, read_only for a node without a patch handler, and the first
  // error of a node's check: then nothing was changed. Otherwise every
  // node gets its part, and the first handler's error is returned.
  absl::Status Patch(std::string_view path, const Json& patch) const
      ABSL_LOCKS_EXCLUDED(mutex_);

  // The JSON Schema of the value at `path`; not_found when it has none.
  [[nodiscard]] absl::StatusOr<Json> Schema(std::string_view path) const
      ABSL_LOCKS_EXCLUDED(mutex_);

 private:
  struct Entry {
    Node node;
    Pointer path;
  };

  // Adds a ValueError for each key of `patch`, at `at` above the nodes,
  // that reaches no node.
  void CheckKeys(Pointer& at, const Json& patch,
                 std::vector<ValueError>& errors) const
      ABSL_SHARED_LOCKS_REQUIRED(mutex_);

  mutable absl::Mutex mutex_;
  std::vector<Entry> entries_ ABSL_GUARDED_BY(mutex_);
};

// Nodes that go together, before what their getters use: those registered
// through it leave the tree with it. Not thread-safe.
class LiveNodes {
 public:
  explicit LiveNodes(LiveTree& tree) : tree_(tree) {}
  LiveNodes(const LiveNodes&) = delete;
  LiveNodes& operator=(const LiveNodes&) = delete;
  ~LiveNodes();

  absl::Status Register(LiveTree::Node node);

 private:
  LiveTree& tree_;
  std::vector<std::string> paths_;
};

}  // namespace wsc_server::config

#endif  // WSC_SERVER_SRC_CONFIG_LIVE_TREE_H_

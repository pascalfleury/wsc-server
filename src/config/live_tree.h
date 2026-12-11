#ifndef WSC_SERVER_SRC_CONFIG_LIVE_TREE_H_
#define WSC_SERVER_SRC_CONFIG_LIVE_TREE_H_

#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "nlohmann/json.hpp"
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

  // Each node's path and current value.
  [[nodiscard]] std::vector<std::pair<std::string, Json>> Values() const
      ABSL_LOCKS_EXCLUDED(mutex_);

  // The JSON Schema of the value at `path`; not_found when it has none.
  [[nodiscard]] absl::StatusOr<Json> Schema(std::string_view path) const
      ABSL_LOCKS_EXCLUDED(mutex_);

 private:
  struct Entry {
    Node node;
    Pointer path;
  };
  mutable absl::Mutex mutex_;
  std::vector<Entry> entries_ ABSL_GUARDED_BY(mutex_);
};

}  // namespace wsc_server::config

#endif  // WSC_SERVER_SRC_CONFIG_LIVE_TREE_H_

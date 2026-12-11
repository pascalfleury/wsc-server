#ifndef WSC_SERVER_SRC_CONFIG_LIVE_TREE_H_
#define WSC_SERVER_SRC_CONFIG_LIVE_TREE_H_

#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "nlohmann/json.hpp"
#include "src/config/json_pointer.h"

namespace wsc_server::config {

// The state or info tree: each node's subtree is read from its owner when
// asked (CONFIG.org, "Nodes"). Register every node before the first Get;
// Get is then as thread-safe as the getters.
class LiveTree {
 public:
  struct Node {
    std::string path;  // JSON Pointer of the subtree the node owns
    Json schema;
    std::function<Json()> get;  // thread-safe
  };

  // Fails when the path overlaps another node's.
  absl::Status Register(Node node);

  // The value at `path`, asking only the nodes at, above or below it;
  // not_found when `path` is not in the tree.
  [[nodiscard]] absl::StatusOr<Json> Get(std::string_view path) const;

  // The JSON Schema of the value at `path`; not_found when it has none.
  [[nodiscard]] absl::StatusOr<Json> Schema(std::string_view path) const;

 private:
  struct Entry {
    Node node;
    Pointer path;
  };
  std::vector<Entry> entries_;
};

}  // namespace wsc_server::config

#endif  // WSC_SERVER_SRC_CONFIG_LIVE_TREE_H_

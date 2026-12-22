#ifndef WSC_SERVER_SRC_SHAPING_RANGE_LOCKS_H_
#define WSC_SERVER_SRC_SHAPING_RANGE_LOCKS_H_

#include <compare>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/synchronization/mutex.h"
#include "src/shaping/universe_merge.h"

namespace wsc_server {

// Where an output sends a universe, as its locks name it: the same after a
// restart.
struct StreamName {
  std::string output;  // as in its path: "sacn"
  std::string where;   // a destination, or "all"
  uint16_t universe = 0;

  friend auto operator<=>(const StreamName&, const StreamName&) = default;
};

struct RangeLock {
  StreamName stream;
  LockedRange range;

  friend bool operator==(const RangeLock&, const RangeLock&) = default;
};

// The locked ranges of every output (D-23). Outlives the streams, so that a
// lock stays until an operator releases it, whatever restarts (D-49): a
// stream adds the ranges it locks, and one that is made starts with those of
// its name. Thread-safe.
class RangeLocks {
 public:
  // Calls `on_change` after each change, on the thread that made it.
  explicit RangeLocks(const std::vector<RangeLock>& locks = {},
                      std::function<void()> on_change = nullptr);

  [[nodiscard]] std::vector<RangeLock> All() const ABSL_LOCKS_EXCLUDED(mutex_);
  [[nodiscard]] std::vector<LockedRange> Of(const StreamName& stream) const
      ABSL_LOCKS_EXCLUDED(mutex_);

  // Changes nothing when the range is locked already, or while paused.
  void Add(const StreamName& stream, const std::vector<LockedRange>& ranges)
      ABSL_LOCKS_EXCLUDED(mutex_);
  void Release(const StreamName& stream, uint16_t first, uint16_t last)
      ABSL_LOCKS_EXCLUDED(mutex_);

  // While the server ends its sessions itself, their sources are not lost.
  void Pause(bool paused) ABSL_LOCKS_EXCLUDED(mutex_);

 private:
  struct Key {
    StreamName stream;
    uint16_t first;
    uint16_t last;

    friend auto operator<=>(const Key&, const Key&) = default;
  };

  const std::function<void()> on_change_;
  mutable absl::Mutex mutex_;
  std::map<Key, LockedRange> locks_ ABSL_GUARDED_BY(mutex_);
  bool paused_ ABSL_GUARDED_BY(mutex_) = false;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_RANGE_LOCKS_H_

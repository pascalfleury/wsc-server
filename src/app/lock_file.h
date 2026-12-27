#ifndef WSC_SERVER_SRC_APP_LOCK_FILE_H_
#define WSC_SERVER_SRC_APP_LOCK_FILE_H_

#include <filesystem>
#include <functional>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "src/shaping/range_locks.h"

namespace wsc_server {

// The locked ranges, kept in a file so that they outlive the process (D-49).
// Writes on a thread of its own: the outputs' strands lock ranges and must
// not wait for the disk.
class LockFile {
 public:
  // Fails when the file cannot be read as it was written: to start without
  // its locks would release them.
  static absl::StatusOr<std::unique_ptr<LockFile>> Open(
      std::filesystem::path file, absl::Duration retry = absl::Seconds(10));

  LockFile(const LockFile&) = delete;
  LockFile& operator=(const LockFile&) = delete;
  // Writes what is not written yet.
  ~LockFile();

  [[nodiscard]] RangeLocks& locks() { return locks_; }
  // Calls `on_change` after each change of the locks, on the thread that made
  // it.
  void OnChange(std::function<void()> on_change) ABSL_LOCKS_EXCLUDED(mutex_) {
    const absl::MutexLock lock(mutex_);
    on_change_ = std::move(on_change);
  }

 private:
  LockFile(std::filesystem::path file, absl::Duration retry,
           const std::vector<RangeLock>& locks);

  void WriteChanges() ABSL_LOCKS_EXCLUDED(mutex_);
  absl::Status Write() const;

  const std::filesystem::path file_;
  const absl::Duration retry_;  // after a failed write
  absl::Mutex mutex_;
  bool changed_ ABSL_GUARDED_BY(mutex_) = false;
  bool stop_ ABSL_GUARDED_BY(mutex_) = false;
  std::function<void()> on_change_ ABSL_GUARDED_BY(mutex_);
  RangeLocks locks_;
  std::thread writer_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_APP_LOCK_FILE_H_

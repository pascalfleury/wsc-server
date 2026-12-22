#ifndef WSC_SERVER_SRC_METRICS_METRICS_H_
#define WSC_SERVER_SRC_METRICS_METRICS_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/synchronization/mutex.h"
#include "libwsc_server/value.h"

namespace wsc_server {

// A count that only goes up. Thread-safe and lock-free.
class Counter {
 public:
  void Add(uint64_t n = 1) { value_.fetch_add(n, std::memory_order_relaxed); }
  [[nodiscard]] uint64_t value() const {
    return value_.load(std::memory_order_relaxed);
  }

 private:
  std::atomic<uint64_t> value_{0};
};

// The counters of one output stream (StreamSlot); null: not counted.
struct StreamCounters {
  Counter* updates = nullptr;    // values received
  Counter* sent = nullptr;       // values sent, repeats included
  Counter* repeats = nullptr;    // sent again for keepalive
  Counter* coalesced = nullptr;  // overwritten before they were sent
};

// The server's counters (F-83, CONFIG.org "Metrics"), one per path. The App
// keeps them for the life of the process and hands them to the components
// it builds, so each counts since the start and since the last restart.
// Thread-safe.
class Metrics {
 public:
  using Path = std::vector<std::string>;
  struct Sample {
    Path path;
    uint64_t since_start;
    uint64_t since_restart;
  };

  // The counter at `path`, created at 0. It lives as long as this object:
  // look it up once, then count without a lock.
  Counter& At(const Path& path) ABSL_LOCKS_EXCLUDED(mutex_);
  // The counters updates, sent, repeats and coalesced under `group` +
  // `stream`. A stream new beyond the stream limit counts under `group` +
  // "other" instead: the sets of streams that ended are kept.
  StreamCounters Stream(const Path& group, const Path& stream = {})
      ABSL_LOCKS_EXCLUDED(mutex_);
  // How many streams (non-empty `stream` paths) get a set of their own.
  void SetStreamLimit(Live<size_t> limit) ABSL_LOCKS_EXCLUDED(mutex_);

  // A restart: since_restart counts from 0 again.
  void Restarted() ABSL_LOCKS_EXCLUDED(mutex_);

  // Every counter, by path.
  [[nodiscard]] std::vector<Sample> Read() const ABSL_LOCKS_EXCLUDED(mutex_);

 private:
  struct Entry {
    Counter counter;
    uint64_t at_restart = 0;
  };

  Counter& AtLocked(const Path& path) ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_);

  mutable absl::Mutex mutex_;
  std::map<Path, std::unique_ptr<Entry>> entries_ ABSL_GUARDED_BY(mutex_);
  std::set<Path> streams_ ABSL_GUARDED_BY(mutex_);  // group + stream
  Live<size_t> stream_limit_ ABSL_GUARDED_BY(mutex_) = 4096;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_METRICS_METRICS_H_

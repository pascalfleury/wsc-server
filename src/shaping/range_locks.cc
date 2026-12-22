#include "src/shaping/range_locks.h"

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

#include "absl/synchronization/mutex.h"
#include "src/shaping/universe_merge.h"

namespace wsc_server {

RangeLocks::RangeLocks(const std::vector<RangeLock>& locks,
                       std::function<void()> on_change)
    : on_change_(std::move(on_change)) {
  for (const RangeLock& lock : locks) {
    locks_.try_emplace({.stream = lock.stream,
                        .first = lock.range.first,
                        .last = lock.range.last},
                       lock.range);
  }
}

std::vector<RangeLock> RangeLocks::All() const {
  const absl::MutexLock lock(mutex_);
  std::vector<RangeLock> all;
  all.reserve(locks_.size());
  for (const auto& [key, range] : locks_) {
    all.push_back({.stream = key.stream, .range = range});
  }
  return all;
}

std::vector<LockedRange> RangeLocks::Of(const StreamName& stream) const {
  const absl::MutexLock lock(mutex_);
  std::vector<LockedRange> ranges;
  for (auto it = locks_.lower_bound({.stream = stream, .first = 0, .last = 0});
       it != locks_.end() && it->first.stream == stream; ++it) {
    ranges.push_back(it->second);
  }
  return ranges;
}

void RangeLocks::Add(const StreamName& stream,
                     const std::vector<LockedRange>& ranges) {
  bool changed = false;
  {
    const absl::MutexLock lock(mutex_);
    if (paused_) return;
    for (const LockedRange& range : ranges) {
      changed |=
          locks_
              .try_emplace(
                  {.stream = stream, .first = range.first, .last = range.last},
                  range)
              .second;
    }
  }
  if (changed && on_change_) on_change_();
}

void RangeLocks::Release(const StreamName& stream, uint16_t first,
                         uint16_t last) {
  {
    const absl::MutexLock lock(mutex_);
    if (locks_.erase({.stream = stream, .first = first, .last = last}) == 0) {
      return;
    }
  }
  if (on_change_) on_change_();
}

void RangeLocks::Pause(bool paused) {
  const absl::MutexLock lock(mutex_);
  paused_ = paused;
}

}  // namespace wsc_server

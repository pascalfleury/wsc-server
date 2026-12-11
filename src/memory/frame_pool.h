#ifndef WSC_SERVER_SRC_MEMORY_FRAME_POOL_H_
#define WSC_SERVER_SRC_MEMORY_FRAME_POOL_H_

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/frame.h"
#include "src/metrics/metrics.h"

namespace wsc_server {

struct FramePoolOptions {
  // A free frame bigger than the request by more than this is not reused; a
  // frame of the requested size is allocated instead.
  size_t max_slot_waste = 1024;
  // Free frames not acquired for longer than this are freed by Sweep(), and
  // may be reused for any smaller request.
  absl::Duration slot_idle_timeout = absl::Seconds(10);
  // Cap on the capacity of all pooled frames (frames on their last use no
  // longer count).
  size_t max_pool_bytes = size_t{64} << 20;
  // Counts the requests the cap refused; null: not counted.
  Counter* exhausted = nullptr;
};

struct FramePoolStats {
  uint64_t allocations = 0;
  uint64_t idle_evictions = 0;
  uint64_t cap_evictions = 0;
  size_t bytes_in_use = 0;
  size_t bytes_free = 0;
};

// Reuses Frames (DATAPATH.org, D-26). The pool keeps a shared_ptr to every
// frame; a frame is free when the pool holds the only reference
// (use_count() == 1). Do not keep weak_ptrs to pooled frames: locking one
// after release would share a frame that is being reused. Thread-safe.
class FramePool final : public FrameSource {
 public:
  explicit FramePool(const Clock& clock, FramePoolOptions options = {});

  FramePool(const FramePool&) = delete;
  FramePool& operator=(const FramePool&) = delete;

  // A Frame with capacity >= `size` and size 0: the most recently acquired
  // free frame that fits and either wastes at most max_slot_waste or is idle,
  // else a new frame. An idle frame that wastes more is handed out one last
  // time and leaves the pool. Fails with ResourceExhausted when the memory cap
  // leaves no room even after dropping free frames.
  absl::StatusOr<std::shared_ptr<Frame>> Acquire(size_t size);

  // Acquire() for `bytes.size()`, filled with a copy of `bytes`.
  absl::StatusOr<std::shared_ptr<const Frame>> AcquireCopy(
      std::span<const uint8_t> bytes) override;

  // Frees free frames idle for longer than slot_idle_timeout. Call about once
  // a second.
  void Sweep();

  FramePoolStats stats() const;

 private:
  struct Slot {
    std::shared_ptr<Frame> frame;
    absl::Time last_acquired;
  };

  // Bytes left unused when `slot` holds `size` bytes; needs capacity >= size.
  static size_t Waste(const Slot& slot, size_t size) {
    return slot.frame->capacity() - size;
  }

  // Drops free frames until `size` more bytes fit under max_pool_bytes.
  bool MakeRoom(size_t size) ABSL_EXCLUSIVE_LOCKS_REQUIRED(mutex_);

  const Clock& clock_;
  const FramePoolOptions options_;

  mutable absl::Mutex mutex_;
  // Recently acquired frames at the back; idle ones gather at the front.
  std::vector<Slot> slots_ ABSL_GUARDED_BY(mutex_);
  FramePoolStats stats_ ABSL_GUARDED_BY(mutex_);
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_MEMORY_FRAME_POOL_H_

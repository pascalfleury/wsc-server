#include "src/memory/frame_pool.h"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <iterator>
#include <memory>
#include <ranges>
#include <span>
#include <utility>
#include <vector>

#include "absl/base/config.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"

namespace wsc_server {
namespace {

// True when the pool holds the only reference. use_count() is a relaxed load;
// the fence orders our reuse after the last owner's release.
bool IsFree(const std::shared_ptr<Frame>& frame) {
  if (frame.use_count() != 1) return false;
#ifdef ABSL_HAVE_THREAD_SANITIZER
  // It does not know fences, but sees that dropping a reference acquires.
  std::shared_ptr<Frame>(frame).reset();
#endif
  std::atomic_thread_fence(std::memory_order_acquire);
  return true;
}

}  // namespace

FramePool::FramePool(const Clock& clock, FramePoolOptions options)
    : clock_(clock), options_(options) {}

absl::StatusOr<std::shared_ptr<Frame>> FramePool::Acquire(size_t size) {
  const absl::Time now = clock_.Now();
  absl::MutexLock lock(mutex_);

  // Most recently acquired first, so surplus frames age out at the front.
  auto reusable = [&](const Slot& slot) {
    return slot.frame->capacity() >= size && IsFree(slot.frame) &&
           (Waste(slot, size) <= options_.max_slot_waste ||
            now - slot.last_acquired > options_.slot_idle_timeout);
  };
  const auto found =
      std::ranges::find_if(slots_ | std::views::reverse, reusable);
  if (found != std::ranges::rend(slots_)) {
    const auto it = std::prev(found.base());
    if (Waste(*it, size) > options_.max_slot_waste) {
      // Idle and too big: hand it out one last time, unpooled, so it is freed
      // after this use instead of staying young by being reused.
      std::shared_ptr<Frame> last_use = std::move(it->frame);
      slots_.erase(it);
      last_use->set_size(0);
      return last_use;
    }
    std::rotate(it, it + 1, slots_.end());  // to the back, no allocation
  } else {
    if (!MakeRoom(size)) {
      if (options_.exhausted != nullptr) options_.exhausted->Add();
      return absl::ResourceExhaustedError("frame pool memory cap reached");
    }
    ++stats_.allocations;
    slots_.push_back(
        {.frame = std::make_shared<Frame>(size), .last_acquired = now});
  }
  Slot& slot = slots_.back();
  slot.last_acquired = now;
  slot.frame->set_size(0);
  return slot.frame;
}

absl::StatusOr<std::shared_ptr<const Frame>> FramePool::AcquireCopy(
    std::span<const uint8_t> bytes) {
  absl::StatusOr<std::shared_ptr<Frame>> frame = Acquire(bytes.size());
  if (!frame.ok()) return frame.status();
  std::ranges::copy(bytes, (*frame)->mutable_buffer().begin());
  (*frame)->set_size(bytes.size());
  return *std::move(frame);
}

void FramePool::Sweep() {
  const absl::Time now = clock_.Now();
  absl::MutexLock lock(mutex_);
  stats_.idle_evictions += std::erase_if(slots_, [&](const Slot& slot) {
    return now - slot.last_acquired > options_.slot_idle_timeout &&
           IsFree(slot.frame);
  });
}

bool FramePool::MakeRoom(size_t size) {
  size_t total = 0;
  for (const Slot& slot : slots_) total += slot.frame->capacity();
  // Drop free frames, least recently acquired first, until `size` fits.
  for (auto it = slots_.begin();
       total + size > options_.max_pool_bytes && it != slots_.end();) {
    if (IsFree(it->frame)) {
      total -= it->frame->capacity();
      it = slots_.erase(it);
      ++stats_.cap_evictions;
    } else {
      ++it;
    }
  }
  return total + size <= options_.max_pool_bytes;
}

FramePoolStats FramePool::stats() const {
  absl::MutexLock lock(mutex_);
  FramePoolStats stats = stats_;
  for (const Slot& slot : slots_) {
    (IsFree(slot.frame) ? stats.bytes_free : stats.bytes_in_use) +=
        slot.frame->capacity();
  }
  return stats;
}

}  // namespace wsc_server

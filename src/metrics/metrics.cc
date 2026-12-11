#include "src/metrics/metrics.h"

#include <memory>
#include <vector>

#include "absl/synchronization/mutex.h"

namespace wsc_server {

Counter& Metrics::At(const Path& path) {
  const absl::MutexLock lock(mutex_);
  std::unique_ptr<Entry>& entry = entries_[path];
  if (entry == nullptr) entry = std::make_unique<Entry>();
  return entry->counter;
}

StreamCounters Metrics::Stream(const Path& path) {
  const auto at = [&](const char* name) {
    Path counter = path;
    counter.emplace_back(name);
    return &At(counter);
  };
  return {.updates = at("updates"),
          .sent = at("sent"),
          .repeats = at("repeats"),
          .coalesced = at("coalesced")};
}

void Metrics::Restarted() {
  const absl::MutexLock lock(mutex_);
  for (auto& [path, entry] : entries_) {
    entry->at_restart = entry->counter.value();
  }
}

std::vector<Metrics::Sample> Metrics::Read() const {
  const absl::MutexLock lock(mutex_);
  std::vector<Sample> samples;
  samples.reserve(entries_.size());
  for (const auto& [path, entry] : entries_) {
    const uint64_t value = entry->counter.value();
    samples.push_back({.path = path,
                       .since_start = value,
                       .since_restart = value - entry->at_restart});
  }
  return samples;
}

}  // namespace wsc_server

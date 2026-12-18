#ifndef WSC_SERVER_TESTING_FAKE_OUTPUT_ADAPTER_H_
#define WSC_SERVER_TESTING_FAKE_OUTPUT_ADAPTER_H_

#include <cstddef>
#include <span>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/synchronization/mutex.h"
#include "libwsc/types.h"
#include "src/routing/message.h"
#include "src/routing/output_adapter.h"
#include "src/shaping/policy.h"

namespace wsc_server {

// Records submitted messages instead of sending them, and reports `result`
// for each at once. Submit() and RemoveSource() may run on other threads; a
// test that reads while they run uses the locked accessors.
class FakeOutputAdapter final : public OutputAdapter {
 public:
  FakeOutputAdapter(wsc::Protocol protocol, std::vector<wsc::Iface> ifaces)
      : protocol_(protocol), ifaces_(std::move(ifaces)) {}

  [[nodiscard]] std::span<const wsc::Protocol> protocols() const override {
    return {&protocol_, 1};
  }
  [[nodiscard]] std::span<const wsc::Iface> ifaces() const override {
    return ifaces_;
  }
  [[nodiscard]] DeliveryModel model() const override {
    return DeliveryModel::kCyclic;
  }
  [[nodiscard]] bool enabled() const override { return enabled_; }
  [[nodiscard]] bool TakesQueries() const override { return takes_queries; }
  [[nodiscard]] bool Reaches(const wsc::Packet& /*packet*/) const override {
    return reaches;
  }
  void Submit(Message message) override {
    Report(message, result);
    const absl::MutexLock lock(mutex_);
    submitted.push_back(std::move(message));
  }
  void RemoveSource(SourceId source) override {
    const absl::MutexLock lock(mutex_);
    removed.push_back(source);
  }

  size_t SubmittedCount() const {
    const absl::MutexLock lock(mutex_);
    return submitted.size();
  }
  std::vector<SourceId> Removed() const {
    const absl::MutexLock lock(mutex_);
    return removed;
  }

  bool enabled_ = true;
  bool takes_queries = false;
  bool reaches = true;
  absl::Status result;
  std::vector<Message> submitted;
  std::vector<SourceId> removed;
  mutable absl::Mutex mutex_;  // guards the vectors while others write

 private:
  wsc::Protocol protocol_;
  std::vector<wsc::Iface> ifaces_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_TESTING_FAKE_OUTPUT_ADAPTER_H_

#ifndef WSC_SERVER_TESTING_CAPTURED_LOG_H_
#define WSC_SERVER_TESTING_CAPTURED_LOG_H_

#include <string>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/log/log_entry.h"
#include "absl/log/log_sink.h"
#include "absl/log/log_sink_registry.h"
#include "absl/synchronization/mutex.h"

namespace wsc_server {

// The messages that are logged while it lives.
class CapturedLog final : public absl::LogSink {
 public:
  CapturedLog() { absl::AddLogSink(this); }
  ~CapturedLog() override { absl::RemoveLogSink(this); }
  CapturedLog(const CapturedLog&) = delete;
  CapturedLog& operator=(const CapturedLog&) = delete;

  void Send(const absl::LogEntry& entry) override {
    const absl::MutexLock lock(mutex_);
    messages_.emplace_back(entry.text_message());
  }
  [[nodiscard]] std::vector<std::string> messages() const {
    const absl::MutexLock lock(mutex_);
    return messages_;
  }

 private:
  mutable absl::Mutex mutex_;
  std::vector<std::string> messages_ ABSL_GUARDED_BY(mutex_);
};

}  // namespace wsc_server

#endif  // WSC_SERVER_TESTING_CAPTURED_LOG_H_

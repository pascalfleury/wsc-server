#ifndef WSC_SERVER_SRC_ROUTING_FAN_IN_H_
#define WSC_SERVER_SRC_ROUTING_FAN_IN_H_

#include <cstddef>
#include <memory>
#include <utility>

#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/synchronization/mutex.h"
#include "libwsc/packet.h"
#include "libwsc_server/packet_handler.h"

namespace wsc_server {

// One reply for a packet that went to `count` adapters (D-46): the first
// error or answer as it comes, otherwise OK once all of them reported.
class FanIn final : public ReplySink {
 public:
  FanIn(std::weak_ptr<ReplySink> reply, size_t count)
      : reply_(std::move(reply)), left_(count) {}

  void OnResult(const wsc::Header& header,
                const absl::Status& status) override {
    {
      const absl::MutexLock lock(mutex_);
      if (done_) return;
      --left_;
      done_ = !status.ok() || left_ == 0;
      if (!done_) return;
    }
    if (const std::shared_ptr<ReplySink> sink = reply_.lock()) {
      sink->OnResult(header, status);
    }
  }

  void OnAnswer(const wsc::Header& header, QueryAnswer answer) override {
    {
      const absl::MutexLock lock(mutex_);
      if (done_) return;
      done_ = true;
    }
    if (const std::shared_ptr<ReplySink> sink = reply_.lock()) {
      sink->OnAnswer(header, std::move(answer));
    }
  }

 private:
  const std::weak_ptr<ReplySink> reply_;
  absl::Mutex mutex_;
  size_t left_ ABSL_GUARDED_BY(mutex_);
  bool done_ ABSL_GUARDED_BY(mutex_) = false;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_ROUTING_FAN_IN_H_

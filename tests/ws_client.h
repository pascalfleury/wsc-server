#ifndef WSC_SERVER_TESTS_WS_CLIENT_H_
#define WSC_SERVER_TESTS_WS_CLIENT_H_

#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc/packet.h"
#include "rtc/rtc.h"

namespace wsc_server {

inline constexpr absl::Duration kWait = absl::Seconds(5);

// A libdatachannel WebSocket client that records what it receives.
class Client {
 public:
  explicit Client(const std::string& url)
      : ws_(rtcCreateWebSocket(url.c_str())) {
    rtcSetUserPointer(ws_, this);
    rtcSetOpenCallback(ws_, [](int, void* p) {
      auto* self = static_cast<Client*>(p);
      absl::MutexLock lock(self->mutex_);
      self->open_ = true;
    });
    rtcSetClosedCallback(ws_, [](int, void* p) {
      auto* self = static_cast<Client*>(p);
      absl::MutexLock lock(self->mutex_);
      self->closed_ = true;
    });
    rtcSetMessageCallback(ws_, [](int, const char* data, int size, void* p) {
      if (size < 0) return;
      auto* self = static_cast<Client*>(p);
      absl::MutexLock lock(self->mutex_);
      self->received_.emplace_back(data, data + size);
    });
  }
  ~Client() { rtcDeleteWebSocket(ws_); }

  bool WaitOpen() {
    return Wait([this] { return open_; });
  }
  bool WaitClosed() {
    return Wait([this] { return closed_; });
  }
  bool WaitReceived(size_t n) {
    return Wait([this, n] { return received_.size() >= n; });
  }

  void Send(std::span<const uint8_t> bytes) {
    rtcSendMessage(ws_, reinterpret_cast<const char*>(bytes.data()),
                   static_cast<int>(bytes.size()));
  }

  // The n-th received packet, decoded; its views point into this client.
  wsc::Packet Received(size_t n) {
    absl::MutexLock lock(mutex_);
    return wsc::Decode(received_.at(n)).value();
  }

 private:
  template <typename F>
  bool Wait(F done) {
    absl::MutexLock lock(mutex_);
    return mutex_.AwaitWithTimeout(absl::Condition(&done), kWait);
  }

  int ws_;
  absl::Mutex mutex_;
  bool open_ ABSL_GUARDED_BY(mutex_) = false;
  bool closed_ ABSL_GUARDED_BY(mutex_) = false;
  std::vector<std::vector<uint8_t>> received_ ABSL_GUARDED_BY(mutex_);
};

}  // namespace wsc_server

#endif  // WSC_SERVER_TESTS_WS_CLIENT_H_

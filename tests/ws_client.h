#ifndef WSC_SERVER_TESTS_WS_CLIENT_H_
#define WSC_SERVER_TESTS_WS_CLIENT_H_

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc/packet.h"
#include "libwsc_server/ws_client.h"

namespace wsc_server {

inline constexpr absl::Duration kWait = absl::Seconds(5);

// A WebSocket client that records what it receives.
class Client {
 public:
  explicit Client(const std::string& url)
      : ws_(WsClient::Open(url, {.on_open =
                                     [this] {
                                       absl::MutexLock lock(mutex_);
                                       open_ = true;
                                     },
                                 .on_message =
                                     [this](std::vector<uint8_t> bytes) {
                                       absl::MutexLock lock(mutex_);
                                       received_.push_back(std::move(bytes));
                                     },
                                 .on_closed =
                                     [this](std::string_view /*error*/) {
                                       absl::MutexLock lock(mutex_);
                                       closed_ = true;
                                     }})
                .value()) {}

  bool WaitOpen() {
    return Wait([this] { return open_; });
  }
  bool WaitClosed() {
    return Wait([this] { return closed_; });
  }
  bool WaitReceived(size_t n) {
    return Wait([this, n] { return received_.size() >= n; });
  }

  void Send(std::span<const uint8_t> bytes) { ws_->Send(bytes); }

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

  absl::Mutex mutex_;
  bool open_ ABSL_GUARDED_BY(mutex_) = false;
  bool closed_ ABSL_GUARDED_BY(mutex_) = false;
  std::vector<std::vector<uint8_t>> received_ ABSL_GUARDED_BY(mutex_);
  // Last: destroyed first, so no callback runs on the members above.
  std::unique_ptr<WsClient> ws_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_TESTS_WS_CLIENT_H_

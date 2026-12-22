#ifndef WSC_SERVER_LIBWSC_SERVER_WS_CLIENT_H_
#define WSC_SERVER_LIBWSC_SERVER_WS_CLIENT_H_

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/statusor.h"

namespace wsc_server {

// A WebSocket client on libdatachannel's C API, for binary messages. The
// callbacks run on libdatachannel's threads, one at a time, and none runs
// once the destructor has returned.
class WsClient {
 public:
  struct Callbacks {
    absl::AnyInvocable<void()> on_open;
    absl::AnyInvocable<void(std::vector<uint8_t>)> on_message;
    // Closed by either side (`error` empty), or failed, or could not
    // connect; may come more than once.
    absl::AnyInvocable<void(std::string_view error)> on_closed;
  };

  // Starts connecting to `url` (ws://host:port/path).
  static absl::StatusOr<std::unique_ptr<WsClient>> Open(const std::string& url,
                                                        Callbacks callbacks);
  // Closes the socket. Never call it from one of its callbacks.
  ~WsClient();

  WsClient(const WsClient&) = delete;
  WsClient& operator=(const WsClient&) = delete;

  // Sends one binary message; dropped unless the socket is open.
  void Send(std::span<const uint8_t> bytes);
  // Whether the server keeps up: false while more than kMaxBufferedBytes
  // (rtc_transports.h) wait to be sent.
  [[nodiscard]] bool Ready() const;

 private:
  WsClient(int ws, Callbacks callbacks)
      : ws_(ws), callbacks_(std::move(callbacks)) {}

  int ws_;
  Callbacks callbacks_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_LIBWSC_SERVER_WS_CLIENT_H_

#include "libwsc_server/ws_client.h"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc_server/rtc_transports.h"
#include "rtc/rtc.h"

namespace wsc_server {

absl::StatusOr<std::unique_ptr<WsClient>> WsClient::Open(const std::string& url,
                                                         Callbacks callbacks) {
  const int ws = rtcCreateWebSocket(url.c_str());
  if (ws < 0) {
    return absl::InvalidArgumentError(
        absl::StrCat("cannot open a WebSocket to ", url));
  }
  // Private constructor: no make_unique.
  std::unique_ptr<WsClient> client(new WsClient(ws, std::move(callbacks)));
  rtcSetUserPointer(ws, client.get());
  rtcSetOpenCallback(ws, [](int, void* ptr) {
    static_cast<WsClient*>(ptr)->callbacks_.on_open();
  });
  rtcSetClosedCallback(ws, [](int, void* ptr) {
    static_cast<WsClient*>(ptr)->callbacks_.on_closed("");
  });
  rtcSetErrorCallback(ws, [](int, const char* error, void* ptr) {
    static_cast<WsClient*>(ptr)->callbacks_.on_closed(error);
  });
  rtcSetMessageCallback(ws, [](int, const char* data, int size, void* ptr) {
    if (size < 0) return;  // text: not WSC
    const auto* bytes = reinterpret_cast<const uint8_t*>(data);
    static_cast<WsClient*>(ptr)->callbacks_.on_message(
        std::vector<uint8_t>(bytes, bytes + size));
  });
  return client;
}

WsClient::~WsClient() { rtcDeleteWebSocket(ws_); }

void WsClient::Send(std::span<const uint8_t> bytes) {
  if (!rtcIsOpen(ws_)) return;
  rtcSendMessage(ws_, reinterpret_cast<const char*>(bytes.data()),
                 static_cast<int>(bytes.size()));
}

bool WsClient::Ready() const {
  return rtcGetBufferedAmount(ws_) <= kMaxBufferedBytes;
}

}  // namespace wsc_server

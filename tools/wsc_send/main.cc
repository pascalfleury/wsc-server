// wsc-send: sends one WSC packet to a server over WebSocket and checks the
// reply. Drives the server by hand and from test scripts; exits 0 when the
// server accepted the packet.
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/flags/usage.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc_server/ws_client.h"
#include "rtc/rtc.h"
#include "src/common/host_port.h"
#include "tools/wsc_send/request.h"

ABSL_FLAG(std::string, url, "ws://127.0.0.1:4515/ws", "Server endpoint.");
ABSL_FLAG(bool, keepalive, false,
          "Send STATE_QUERY(KEEPALIVE) instead of STREAM_CHANNELS.");
ABSL_FLAG(std::string, protocol, "sacn",
          "sacn, artnet or dmx512 (USB DMX ports).");
ABSL_FLAG(std::string, iface, "usb", "For dmx512: usb or serial.");
ABSL_FLAG(uint16_t, universe, 1,
          "Universe (sACN: 1-63999; Art-Net: Port-Address 0-32767).");
ABSL_FLAG(uint16_t, start, 1, "First channel (1-512).");
ABSL_FLAG(std::string, values, "255",
          "Channel values: comma-separated 0-255; v*n repeats v n times.");
ABSL_FLAG(std::string, dest, "",
          "sacn, artnet: unicast receiver a.b.c.d[:port], default multicast "
          "(sACN) or broadcast (Art-Net). dmx512: "
          "USB ID vvvv:pppp (usb) or port index (serial), default every "
          "port of the universe.");
ABSL_FLAG(uint32_t, priority, 100, "Merge priority (sACN: 0-200).");
ABSL_FLAG(absl::Duration, timeout, absl::Seconds(3),
          "How long to wait for the connection and for the reply.");

namespace wsc_server::wsc_send {
namespace {

constexpr uint32_t kPacketId = 1;
constexpr uint16_t kSacnPort = 5568;
constexpr uint16_t kArtNetPort = 6454;

// A WebSocket client that keeps the first reply.
class Client {
 public:
  explicit Client(const std::string& url) {
    absl::StatusOr<std::unique_ptr<WsClient>> ws = WsClient::Open(
        url, {.on_open = [this] { Set([](Client& c) { c.open_ = true; }); },
              .on_message =
                  [this](std::vector<uint8_t> bytes) {
                    if (IsFeedback(bytes)) return;
                    Set([&bytes](Client& c) {
                      if (!c.reply_) c.reply_ = std::move(bytes);
                    });
                  },
              .on_closed =
                  [this](std::string_view error) {
                    Set([error](Client& c) {
                      c.closed_ = true;
                      if (c.error_.empty()) c.error_ = error;
                    });
                  }});
    if (ws.ok()) {
      ws_ = *std::move(ws);
    } else {
      error_ = ws.status().message();
    }
  }

  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;

  absl::Status Connect(absl::Duration timeout) {
    absl::MutexLock lock(mutex_);
    mutex_.AwaitWithTimeout(
        absl::Condition(
            +[](Client* c) { return c->open_ || c->Failed(); }, this),
        timeout);
    if (open_) return absl::OkStatus();
    return absl::UnavailableError(
        absl::StrCat("cannot connect", error_.empty() ? "" : ": ", error_));
  }

  void Send(const std::vector<uint8_t>& packet) { ws_->Send(packet); }

  absl::StatusOr<std::vector<uint8_t>> Reply(absl::Duration timeout) {
    absl::MutexLock lock(mutex_);
    mutex_.AwaitWithTimeout(
        absl::Condition(
            +[](Client* c) { return c->reply_.has_value() || c->Failed(); },
            this),
        timeout);
    if (reply_) return *reply_;
    return absl::DeadlineExceededError(
        closed_ ? "connection closed without a reply" : "no reply");
  }

 private:
  template <typename F>
  void Set(F update) {
    absl::MutexLock lock(mutex_);
    update(*this);
  }
  [[nodiscard]] bool Failed() const ABSL_SHARED_LOCKS_REQUIRED(mutex_) {
    return closed_ || !error_.empty();
  }

  absl::Mutex mutex_;
  bool open_ ABSL_GUARDED_BY(mutex_) = false;
  bool closed_ ABSL_GUARDED_BY(mutex_) = false;
  std::string error_ ABSL_GUARDED_BY(mutex_);
  std::optional<std::vector<uint8_t>> reply_ ABSL_GUARDED_BY(mutex_);
  // Last: destroyed first, so no callback runs on the members above.
  std::unique_ptr<WsClient> ws_;
};

absl::StatusOr<std::vector<uint8_t>> PacketFromFlags() {
  if (absl::GetFlag(FLAGS_keepalive)) return EncodeKeepalive(kPacketId);
  const uint32_t priority = absl::GetFlag(FLAGS_priority);
  if (priority > 0xFF) {
    return absl::InvalidArgumentError("--priority must fit in one byte");
  }
  ChannelsRequest request{.universe = absl::GetFlag(FLAGS_universe),
                          .start_channel = absl::GetFlag(FLAGS_start),
                          .values = {},
                          .target = UdpTarget{},
                          .priority = static_cast<uint8_t>(priority)};
  absl::StatusOr<std::vector<uint8_t>> values =
      ParseValues(absl::GetFlag(FLAGS_values));
  if (!values.ok()) return values.status();
  request.values = *std::move(values);
  const std::string protocol = absl::GetFlag(FLAGS_protocol);
  if (protocol == "dmx512") {
    absl::StatusOr<Dmx512Target> target = ParseDmx512Target(
        absl::GetFlag(FLAGS_iface), absl::GetFlag(FLAGS_dest));
    if (!target.ok()) return target.status();
    request.target = *std::move(target);
  } else if (protocol == "sacn" || protocol == "artnet") {
    const bool artnet = protocol == "artnet";
    UdpTarget target{
        .protocol = artnet ? wsc::Protocol::kArtNet : wsc::Protocol::kSacn,
        .unicast = std::nullopt};
    if (const std::string dest = absl::GetFlag(FLAGS_dest); !dest.empty()) {
      absl::StatusOr<wsc::Ipv4AddrData> unicast =
          ParseIpv4AddrData(dest, artnet ? kArtNetPort : kSacnPort);
      if (!unicast.ok()) return unicast.status();
      target.unicast = *unicast;
    }
    request.target = target;
  } else {
    return absl::InvalidArgumentError(absl::StrCat(
        "--protocol \"", protocol, "\" is not sacn, artnet or dmx512"));
  }
  return EncodeChannels(request, kPacketId);
}

absl::Status Run() {
  const absl::StatusOr<std::vector<uint8_t>> packet = PacketFromFlags();
  if (!packet.ok()) return packet.status();
  const absl::Duration timeout = absl::GetFlag(FLAGS_timeout);

  Client client(absl::GetFlag(FLAGS_url));
  if (absl::Status status = client.Connect(timeout); !status.ok()) {
    return status;
  }
  client.Send(*packet);
  const absl::StatusOr<std::vector<uint8_t>> reply = client.Reply(timeout);
  if (!reply.ok()) return reply.status();
  return CheckReply(*reply, kPacketId);
}

}  // namespace
}  // namespace wsc_server::wsc_send

int main(int argc, char** argv) {
  absl::SetProgramUsageMessage(
      "Sends one WSC packet over WebSocket and checks the server's reply.\n"
      "  wsc-send --universe=1 --values=255*512 --dest=127.0.0.1\n"
      "  wsc-send --keepalive");
  absl::ParseCommandLine(argc, argv);
  const absl::Status status = wsc_server::wsc_send::Run();
  rtcCleanup();  // joins libdatachannel's threads before static destructors
  if (status.ok()) {
    std::cout << "ok\n";
    return EXIT_SUCCESS;
  }
  std::cerr << "wsc-send: " << status << "\n";
  return EXIT_FAILURE;
}

#ifndef WSC_SERVER_SRC_OUTPUTS_ARTNET_ARTNET_LISTENER_H_
#define WSC_SERVER_SRC_OUTPUTS_ARTNET_ARTNET_LISTENER_H_

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/random/random.h"
#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"
#include "src/artnet/artnet.h"
#include "src/outputs/datagram_sender.h"

namespace wsc_server {

struct ArtNetListenerOptions {
  uint16_t port = artnet::kPort;        // 0: any free port (tests)
  uint16_t reply_port = artnet::kPort;  // where pollers listen
  // Where to send an ArtPoll every 2.5 s while active: the directed
  // broadcast address of each interface. Empty: no polling.
  std::vector<Ipv4Endpoint> poll_to;
  // Art-Net 4 to the letter (D-38): no reply to a targeted ArtPoll (the
  // server has no ports in any range), and a random delay of up to 1 s
  // before each reply. Otherwise every ArtPoll gets an immediate reply, as
  // QLC+ does.
  bool strict = false;
  std::string short_name = "wsc-server";
  std::string long_name = "wsc-server";
  // Called on the listener's strand with each ArtPollReply received.
  absl::AnyInvocable<void(const artnet::Node&)> on_node;
};

// The server's Art-Net socket on UDP port 6454, on its own strand: while
// the Art-Net output has streams, polls the network as Art-Net 4 requires of
// every controller (QLC+ too polls only while an output is open); answers
// ArtPoll with an ArtPollReply sent to the poller (the server shows up as a
// controller without DMX ports), and reports the nodes that answer. Must
// outlive the io_context's run; destroy it only after the io_context has
// stopped.
class ArtNetListener {
 public:
  static constexpr std::chrono::milliseconds kPollInterval{2500};

  static absl::StatusOr<std::unique_ptr<ArtNetListener>> Create(
      const asio::any_io_executor& executor, ArtNetListenerOptions options);

  // Starts receiving; call once.
  void Start();
  // Starts polling (at once, then every kPollInterval) or stops it. Thread-
  // safe.
  void SetActive(bool active);
  [[nodiscard]] uint16_t port() const { return port_; }

 private:
  ArtNetListener(asio::strand<asio::any_io_executor> strand,
                 asio::ip::udp::socket socket, ArtNetListenerOptions options);

  void Receive();
  void OnPoll(const artnet::Poll& poll, const asio::ip::address_v4& poller);
  void Reply(const asio::ip::address_v4& poller);
  void Poll();

  asio::strand<asio::any_io_executor> strand_;
  asio::ip::udp::socket socket_;
  asio::steady_timer poll_timer_;
  ArtNetListenerOptions options_;
  uint16_t port_;
  bool polling_ = false;
  uint16_t replies_ = 0;  // counts in the node report, 0-9999
  absl::BitGen random_;
  std::array<uint8_t, 1500> buffer_{};  // one Ethernet MTU
  std::array<uint8_t, artnet::kPollReplySize> reply_{};
  asio::ip::udp::endpoint from_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_ARTNET_ARTNET_LISTENER_H_

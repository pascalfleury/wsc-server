#ifndef WSC_SERVER_SRC_OUTPUTS_ARTNET_ARTNET_LISTENER_H_
#define WSC_SERVER_SRC_OUTPUTS_ARTNET_ARTNET_LISTENER_H_

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/random/random.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/value.h"
#include "src/artnet/artnet.h"
#include "src/outputs/datagram_sender.h"

namespace wsc_server {

struct ArtNetListenerOptions {
  uint16_t port = artnet::kPort;        // 0: any free port (tests)
  uint16_t reply_port = artnet::kPort;  // where pollers listen
  // Where to send an ArtPoll every `poll_interval` while active: the directed
  // broadcast address of each interface.
  std::vector<Ipv4Endpoint> poll_to;
  Live<absl::Duration> poll_interval = absl::Milliseconds(2500);
  // Art-Net 4 to the letter (D-38): no reply to a targeted ArtPoll (the
  // server has no ports in any range), and a random delay of up to 1 s
  // before each reply. Otherwise every ArtPoll gets an immediate reply, as
  // QLC+ does.
  bool strict = false;
  std::string short_name = "wsc-server";
  std::string long_name = "wsc-server";
  // Polls all the time, not only while active.
  bool always_poll = false;
  // Called on the listener's strand with each ArtPollReply, ArtTodData and
  // ArtRdm received; `from` is the sender's address.
  absl::AnyInvocable<void(const artnet::Node&)> on_node;
  absl::AnyInvocable<void(const std::array<uint8_t, 4>& from,
                          const artnet::TodData&)>
      on_tod = nullptr;
  absl::AnyInvocable<void(const std::array<uint8_t, 4>& from,
                          const artnet::RdmPacket&)>
      on_rdm = nullptr;
};

// The server's Art-Net socket on UDP port 6454, on its own strand: while
// the Art-Net output has streams, or always when asked to, polls the network as
// Art-Net 4 requires of every controller (QLC+ too polls only while an output
// is open); answers ArtPoll with an ArtPollReply sent to the poller (the server
// shows up as a controller without DMX ports), and reports the nodes that
// answer and what their RDM ports send. As a DatagramSender, sends from that
// port: gateways send their RDM answers there. Must outlive the io_context's
// run; destroy it only after the io_context has stopped.
class ArtNetListener final : public DatagramSender {
 public:
  static absl::StatusOr<std::unique_ptr<ArtNetListener>> Create(
      const asio::any_io_executor& executor, ArtNetListenerOptions options);

  // Starts receiving; call once.
  void Start();
  // Starts polling (at once, then every poll_interval) or stops it. Thread-
  // safe.
  void SetActive(bool active);
  // From the next ArtPoll on; see ArtNetListenerOptions. Thread-safe.
  void SetPollTo(std::vector<Ipv4Endpoint> poll_to);
  // Sends from the listener's strand, so a failure is only logged. Thread-
  // safe.
  absl::Status Send(const Ipv4Endpoint& to,
                    std::span<const uint8_t> datagram) override;
  [[nodiscard]] uint16_t port() const { return port_; }

 private:
  ArtNetListener(asio::strand<asio::any_io_executor> strand,
                 asio::ip::udp::socket socket, ArtNetListenerOptions options);

  void Receive();
  // All but ArtPoll.
  void Report(const artnet::Received& received,
              const std::array<uint8_t, 4>& from);
  // The server's own answer: its broadcast ArtPoll reaches it too.
  bool IsSelf(const artnet::Node& node);
  void SendNow(const Ipv4Endpoint& to, std::span<const uint8_t> datagram);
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

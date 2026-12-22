#ifndef WSC_SERVER_SRC_OUTPUTS_UDP_SENDER_H_
#define WSC_SERVER_SRC_OUTPUTS_UDP_SENDER_H_

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"
#include "src/outputs/datagram_sender.h"

namespace wsc_server {

// Sends IPv4 UDP datagrams, unicast, multicast or broadcast. Multicast goes
// out on each of `multicast_interfaces` (their IPv4 addresses), so that the
// lighting network gets it when another one has the default route; one
// that cannot be used is logged and left out. With none, the OS chooses one.
// Send() is synchronous; the adapters' strands may call it at the same time
// (Asio allows concurrent send_to() on one socket).
class UdpSender final : public DatagramSender {
 public:
  static absl::StatusOr<std::unique_ptr<UdpSender>> Create(
      asio::io_context& io,
      std::span<const std::array<uint8_t, 4>> multicast_interfaces = {});

  absl::Status Send(const Ipv4Endpoint& to,
                    std::span<const uint8_t> datagram) override;

 private:
  explicit UdpSender(asio::ip::udp::socket socket)
      : socket_(std::move(socket)) {}

  absl::Status SendOn(asio::ip::udp::socket& socket,
                      const asio::ip::udp::endpoint& to,
                      std::span<const uint8_t> datagram);

  asio::ip::udp::socket socket_;
  std::vector<asio::ip::udp::socket> multicast_;  // one per interface
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_UDP_SENDER_H_

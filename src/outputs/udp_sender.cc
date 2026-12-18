#include "src/outputs/udp_sender.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc_server/asio.h"

namespace wsc_server {

absl::StatusOr<std::unique_ptr<UdpSender>> UdpSender::Create(
    asio::io_context& io,
    std::span<const std::array<uint8_t, 4>> multicast_interfaces) {
  asio::ip::udp::socket socket(io);
  asio::error_code ec;
  if (socket.open(asio::ip::udp::v4(), ec)) {
    return absl::UnavailableError(
        absl::StrCat("cannot open UDP socket: ", ec.message()));
  }
  if (socket.set_option(asio::socket_base::broadcast(true), ec)) {
    return absl::UnavailableError(
        absl::StrCat("cannot allow UDP broadcast: ", ec.message()));
  }
  auto sender = std::unique_ptr<UdpSender>(new UdpSender(std::move(socket)));
  for (const std::array<uint8_t, 4>& address : multicast_interfaces) {
    const asio::ip::address_v4 interface(address);
    asio::ip::udp::socket& out = sender->multicast_.emplace_back(io);
    if (out.open(asio::ip::udp::v4(), ec) ||
        out.set_option(asio::ip::multicast::outbound_interface(interface),
                       ec)) {
      return absl::UnavailableError(absl::StrCat("cannot send multicast on ",
                                                 interface.to_string(), ": ",
                                                 ec.message()));
    }
  }
  return sender;
}

absl::Status UdpSender::Send(const Ipv4Endpoint& to,
                             std::span<const uint8_t> datagram) {
  const asio::ip::udp::endpoint endpoint(asio::ip::address_v4(to.address),
                                         to.port);
  if (!endpoint.address().is_multicast() || multicast_.empty()) {
    return SendOn(socket_, endpoint, datagram);
  }
  absl::Status status = absl::OkStatus();
  for (asio::ip::udp::socket& socket : multicast_) {
    status.Update(SendOn(socket, endpoint, datagram));
  }
  return status;
}

absl::Status UdpSender::SendOn(asio::ip::udp::socket& socket,
                               const asio::ip::udp::endpoint& to,
                               std::span<const uint8_t> datagram) {
  asio::error_code ec;
  socket.send_to(asio::buffer(datagram.data(), datagram.size()), to, 0, ec);
  if (ec) {
    return absl::UnavailableError(
        absl::StrCat("UDP send to ", to.address().to_string(), ":", to.port(),
                     " failed: ", ec.message()));
  }
  return absl::OkStatus();
}

}  // namespace wsc_server

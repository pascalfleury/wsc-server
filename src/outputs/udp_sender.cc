#include "src/outputs/udp_sender.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "libwsc_server/asio.h"
#include "src/common/host_port.h"
#include "src/outputs/network_interfaces.h"
#include "src/platform/ip_address.h"

namespace wsc_server {

absl::StatusOr<std::unique_ptr<UdpSender>> UdpSender::Create(
    asio::io_context& io, const MulticastInterfaces& interfaces) {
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
  auto sender =
      std::unique_ptr<UdpSender>(new UdpSender(io, std::move(socket)));
  sender->SetMulticastInterfaces(interfaces);
  return sender;
}

void UdpSender::SetMulticastInterfaces(const MulticastInterfaces& interfaces) {
  std::shared_ptr<Sockets> sockets;
  if (interfaces) {
    sockets = std::make_shared<Sockets>();
    for (const Ipv4Address& address : *interfaces) {
      asio::ip::udp::socket out(io_);
      asio::error_code ec;
      if (out.open(asio::ip::udp::v4(), ec) ||
          out.set_option(asio::ip::multicast::outbound_interface(
                             asio::ip::address_v4(address)),
                         ec)) {
        // It may have gone since the caller listed it.
        LOG(WARNING) << "no multicast on " << ToString(address) << ": "
                     << ec.message();
        continue;
      }
      sockets->push_back(std::move(out));
    }
  }
  const absl::MutexLock lock(mutex_);
  multicast_ = std::move(sockets);
}

absl::Status UdpSender::Send(const Ipv4Endpoint& to,
                             std::span<const uint8_t> datagram) {
  const asio::ip::udp::endpoint endpoint(asio::ip::address_v4(to.address),
                                         to.port);
  std::shared_ptr<Sockets> multicast;
  if (endpoint.address().is_multicast()) {
    const absl::MutexLock lock(mutex_);
    multicast = multicast_;
  }
  if (multicast == nullptr) return SendOn(socket_, endpoint, datagram);
  if (multicast->empty()) {
    return absl::UnavailableError("no network interface for multicast");
  }
  absl::Status status = absl::OkStatus();
  for (asio::ip::udp::socket& socket : *multicast) {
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

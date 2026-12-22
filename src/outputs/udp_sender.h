#ifndef WSC_SERVER_SRC_OUTPUTS_UDP_SENDER_H_
#define WSC_SERVER_SRC_OUTPUTS_UDP_SENDER_H_

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "libwsc_server/asio.h"
#include "src/outputs/datagram_sender.h"
#include "src/outputs/network_interfaces.h"

namespace wsc_server {

// Sends IPv4 UDP datagrams, unicast, multicast or broadcast. Multicast goes
// out on each of the interfaces it is given, so that the lighting network gets
// it when another one has the default route; one that cannot be used is logged
// and left out. Send() is synchronous; the adapters' strands may call it at
// the same time (Asio allows concurrent send_to() on one socket).
class UdpSender final : public DatagramSender {
 public:
  static absl::StatusOr<std::unique_ptr<UdpSender>> Create(
      asio::io_context& io, const MulticastInterfaces& interfaces = {});

  // Sends multicast on these from now on, through new sockets: one of an
  // interface that went and is back would fail. Thread-safe.
  void SetMulticastInterfaces(const MulticastInterfaces& interfaces)
      ABSL_LOCKS_EXCLUDED(mutex_);

  absl::Status Send(const Ipv4Endpoint& to,
                    std::span<const uint8_t> datagram) override;

 private:
  using Sockets = std::vector<asio::ip::udp::socket>;

  UdpSender(asio::io_context& io, asio::ip::udp::socket socket)
      : io_(io), socket_(std::move(socket)) {}

  absl::Status SendOn(asio::ip::udp::socket& socket,
                      const asio::ip::udp::endpoint& to,
                      std::span<const uint8_t> datagram);

  asio::io_context& io_;
  asio::ip::udp::socket socket_;
  absl::Mutex mutex_;
  // One per interface; null: the OS chooses. Shared with the sends that run.
  std::shared_ptr<Sockets> multicast_ ABSL_GUARDED_BY(mutex_);
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_UDP_SENDER_H_

#ifndef WSC_SERVER_SRC_OUTPUTS_MULTICAST_RECEIVER_H_
#define WSC_SERVER_SRC_OUTPUTS_MULTICAST_RECEIVER_H_

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"
#include "src/outputs/network_interfaces.h"
#include "src/platform/ip_address.h"

namespace wsc_server {

// Receives the UDP datagrams of a port, also those to the multicast groups it
// joins on each of its interfaces. What cannot be opened or joined is logged
// and tried again every `retry`. Lives on its strand, but for
// SetInterfaces(); must outlive the io_context's run.
class MulticastReceiver {
 public:
  using Address = Ipv4Address;
  using Handler = absl::AnyInvocable<void(std::span<const uint8_t> datagram,
                                          const Address& from)>;
  struct Options {
    std::string what;                // for the log: "sACN input"
    uint16_t port = 0;               // 0: any free port (tests)
    MulticastInterfaces interfaces;  // to join on
    // Take only what is sent to this group, where the system can.
    std::optional<Address> only = std::nullopt;
    std::chrono::milliseconds retry = std::chrono::seconds(5);
  };

  // Fails when it cannot listen on the port.
  static absl::StatusOr<std::unique_ptr<MulticastReceiver>> Create(
      asio::strand<asio::any_io_executor> strand, Options options,
      Handler handler);

  // Starts receiving; call once.
  void Start();
  void Join(const Address& group);
  // Joins all groups on these from now on, through new sockets: what a system
  // does with the groups of an interface that goes and comes back differs.
  // Thread-safe.
  void SetInterfaces(MulticastInterfaces interfaces);

  [[nodiscard]] uint16_t port() const { return options_.port; }
  [[nodiscard]] size_t groups() const { return groups_.size(); }
  // Groups joined, counted on each interface.
  [[nodiscard]] size_t joined() const { return joined_.size(); }

 private:
  MulticastReceiver(asio::strand<asio::any_io_executor> strand, Options options,
                    Handler handler);

  absl::Status Open();
  // Opens and joins what is missing, and comes back later for what fails.
  void Update();
  asio::error_code JoinOn(const Address& group, const Address& interface);
  void Receive();

  asio::strand<asio::any_io_executor> strand_;
  Options options_;
  Handler handler_;
  asio::ip::udp::socket socket_;
  // Sockets that only hold group joins: Linux allows 20 per socket
  // (igmp_max_memberships), and delivers every group joined on the host
  // to socket_.
  std::vector<asio::ip::udp::socket> members_;
  std::set<Address> groups_;                      // wanted, joined or not
  std::set<std::pair<Address, Address>> joined_;  // group, interface
  asio::steady_timer retry_;
  bool started_ = false;
  int opened_ = 0;                      // counts the sockets
  std::array<uint8_t, 1500> buffer_{};  // one Ethernet MTU
  asio::ip::udp::endpoint from_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_MULTICAST_RECEIVER_H_

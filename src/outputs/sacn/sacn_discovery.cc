#include "src/outputs/sacn/sacn_discovery.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "libwsc_server/asio.h"
#include "src/common/host_port.h"
#include "src/e131/e131.h"
#include "src/outputs/network_interfaces.h"

namespace wsc_server {

namespace {

asio::ip::address_v4 Group() {
  return asio::ip::address_v4(e131::MulticastAddress(e131::kDiscoveryUniverse));
}

absl::StatusOr<asio::ip::udp::socket> Open(
    const asio::strand<asio::any_io_executor>& strand, uint16_t port) {
  asio::ip::udp::socket socket(strand);
  asio::error_code ec;
  // Other sACN receivers listen on the same port, also the server's own input.
  // Bound to the group, this socket takes no unicast sACN away from them.
  // shortcut: Windows binds only to addresses of its own, and gives unicast to
  // the first socket on the port, so a receiver started after the server gets
  // none; listen through SacnInput's socket only if users run into it.
  if (socket.open(asio::ip::udp::v4(), ec) ||
      socket.set_option(asio::socket_base::reuse_address(true), ec) ||
      (socket.bind({Group(), port}, ec) &&
       socket.bind({asio::ip::address_v4::any(), port}, ec))) {
    return absl::UnavailableError(
        absl::StrCat("cannot listen for sACN sources on UDP port ", port, ": ",
                     ec.message()));
  }
  return socket;
}

// One that fails is logged and left out: it may be back later.
void Join(asio::ip::udp::socket& socket,
          const MulticastInterfaces& interfaces) {
  const std::vector<std::array<uint8_t, 4>> any = {{}};  // the OS chooses
  for (const std::array<uint8_t, 4>& interface : interfaces.value_or(any)) {
    asio::error_code ec;
    if (socket.set_option(asio::ip::multicast::join_group(
                              Group(), asio::ip::address_v4(interface)),
                          ec)) {
      LOG(WARNING) << "no sACN sources from the interface " << Dotted(interface)
                   << ": " << ec.message();
    }
  }
}

}  // namespace

absl::StatusOr<std::unique_ptr<SacnDiscovery>> SacnDiscovery::Create(
    const asio::any_io_executor& executor, const Clock& clock,
    const SacnDiscoveryOptions& options, DeviceTable& devices) {
  asio::strand<asio::any_io_executor> strand = asio::make_strand(executor);
  absl::StatusOr<asio::ip::udp::socket> socket = Open(strand, options.port);
  if (!socket.ok()) return socket.status();
  Join(*socket, options.interfaces);
  return std::unique_ptr<SacnDiscovery>(new SacnDiscovery(
      std::move(strand), *std::move(socket), clock, options, devices));
}

SacnDiscovery::SacnDiscovery(asio::strand<asio::any_io_executor> strand,
                             asio::ip::udp::socket socket, const Clock& clock,
                             const SacnDiscoveryOptions& options,
                             DeviceTable& devices)
    : strand_(std::move(strand)),
      socket_(std::move(socket)),
      timer_(strand_, [this] { Tick(clock_.Now()); }),
      clock_(clock),
      port_(socket_.local_endpoint().port()),
      own_cid_(options.own_cid),
      sources_(options.max_sources, devices) {}

void SacnDiscovery::Start() {
  asio::post(strand_, [this] { Receive(); });
}

void SacnDiscovery::SetInterfaces(MulticastInterfaces interfaces) {
  asio::post(strand_, [this, interfaces = std::move(interfaces)] {
    ++opened_;
    socket_ = asio::ip::udp::socket(strand_);  // closes it: frees the port
    absl::StatusOr<asio::ip::udp::socket> socket = Open(strand_, port_);
    if (!socket.ok()) {
      LOG(ERROR) << socket.status();
      return;
    }
    Join(*socket, interfaces);
    socket_ = *std::move(socket);
    Receive();
  });
}

void SacnDiscovery::Receive() {
  socket_.async_receive_from(
      asio::buffer(buffer_), from_,
      [this, opened = opened_](const asio::error_code& ec, size_t size) {
        if (ec == asio::error::operation_aborted || opened != opened_) return;
        if (!ec && from_.address().is_v4()) {
          const absl::Time now = clock_.Now();
          OnDatagram(std::span(buffer_).first(size), now);
          Tick(now);
        }
        Receive();
      });
}

void SacnDiscovery::OnDatagram(std::span<const uint8_t> datagram,
                               absl::Time now) {
  const absl::StatusOr<e131::Received> packet = e131::Decode(datagram);
  if (!packet.ok()) return;
  // Bound to any address, it also gets the levels that the host receives.
  if (const auto* page = std::get_if<e131::DiscoveryPacket>(&*packet);
      page != nullptr && page->cid != own_cid_) {
    sources_.OnPacket(*page, from_.address().to_v4().to_bytes(), now);
  }
}

void SacnDiscovery::Tick(absl::Time now) {
  timer_.ArmFor(sources_.Tick(now), now);
}

}  // namespace wsc_server

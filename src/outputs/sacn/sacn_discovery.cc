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

namespace wsc_server {

absl::StatusOr<std::unique_ptr<SacnDiscovery>> SacnDiscovery::Create(
    const asio::any_io_executor& executor, const Clock& clock,
    const SacnDiscoveryOptions& options, DeviceTable& devices) {
  asio::strand<asio::any_io_executor> strand = asio::make_strand(executor);
  asio::ip::udp::socket socket(strand);
  const asio::ip::address_v4 group(
      e131::MulticastAddress(e131::kDiscoveryUniverse));
  asio::error_code ec;
  // Other sACN receivers listen on the same port, also the server's own input.
  // Bound to the group, this socket takes no unicast sACN away from them.
  // shortcut: Windows binds only to addresses of its own, and gives unicast to
  // the first socket on the port, so a receiver started after the server gets
  // none; listen through SacnInput's socket only if users run into it.
  if (socket.open(asio::ip::udp::v4(), ec) ||
      socket.set_option(asio::socket_base::reuse_address(true), ec) ||
      (socket.bind({group, options.port}, ec) &&
       socket.bind({asio::ip::address_v4::any(), options.port}, ec))) {
    return absl::UnavailableError(
        absl::StrCat("cannot listen for sACN sources on UDP port ",
                     options.port, ": ", ec.message()));
  }
  std::vector<std::array<uint8_t, 4>> interfaces(options.interfaces.begin(),
                                                 options.interfaces.end());
  if (interfaces.empty()) interfaces.push_back({});
  size_t joined = 0;
  for (const std::array<uint8_t, 4>& interface : interfaces) {
    if (socket.set_option(asio::ip::multicast::join_group(
                              group, asio::ip::address_v4(interface)),
                          ec)) {
      LOG(WARNING) << "no sACN sources from the interface " << Dotted(interface)
                   << ": " << ec.message();
    } else {
      ++joined;
    }
  }
  if (joined == 0) {
    return absl::UnavailableError(absl::StrCat(
        "cannot join the group ", group.to_string(), ": ", ec.message()));
  }
  return std::unique_ptr<SacnDiscovery>(new SacnDiscovery(
      std::move(strand), std::move(socket), clock, options, devices));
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

void SacnDiscovery::Receive() {
  socket_.async_receive_from(asio::buffer(buffer_), from_,
                             [this](const asio::error_code& ec, size_t size) {
                               if (ec == asio::error::operation_aborted) return;
                               if (!ec && from_.address().is_v4()) {
                                 const absl::Time now = clock_.Now();
                                 OnDatagram(std::span(buffer_).first(size),
                                            now);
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

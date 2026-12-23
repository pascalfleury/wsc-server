#include "src/outputs/sacn/sacn_discovery.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <variant>

#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "libwsc_server/asio.h"
#include "src/e131/e131.h"
#include "src/outputs/multicast_receiver.h"

namespace wsc_server {

absl::StatusOr<std::unique_ptr<SacnDiscovery>> SacnDiscovery::Create(
    const asio::any_io_executor& executor, const Clock& clock,
    const SacnDiscoveryOptions& options, DeviceTable& devices) {
  auto discovery = std::unique_ptr<SacnDiscovery>(
      new SacnDiscovery(asio::make_strand(executor), clock, options, devices));
  const std::array<uint8_t, 4> group =
      e131::MulticastAddress(e131::kDiscoveryUniverse);
  // Other sACN receivers listen on the same port, also the server's own input.
  // Bound to the group, this one takes no unicast sACN away from them.
  // shortcut: Windows binds only to addresses of its own, and gives unicast to
  // the first socket on the port, so a receiver started after the server gets
  // none; listen through SacnInput's socket only if users run into it.
  absl::StatusOr<std::unique_ptr<MulticastReceiver>> receiver =
      MulticastReceiver::Create(
          discovery->strand_,
          {.what = "sACN sources",
           .port = options.port,
           .interfaces = options.interfaces,
           .only = group},
          [self = discovery.get()](std::span<const uint8_t> datagram,
                                   const std::array<uint8_t, 4>& from) {
            const absl::Time now = self->clock_.Now();
            self->OnDatagram(datagram, from, now);
            self->Tick(now);
          });
  if (!receiver.ok()) return receiver.status();
  (*receiver)->Join(group);
  discovery->receiver_ = *std::move(receiver);
  return discovery;
}

SacnDiscovery::SacnDiscovery(asio::strand<asio::any_io_executor> strand,
                             const Clock& clock,
                             const SacnDiscoveryOptions& options,
                             DeviceTable& devices)
    : strand_(std::move(strand)),
      timer_(strand_, [this] { Tick(clock_.Now()); }),
      clock_(clock),
      own_cid_(options.own_cid),
      sources_(options.max_sources, devices) {}

void SacnDiscovery::OnDatagram(std::span<const uint8_t> datagram,
                               const std::array<uint8_t, 4>& from,
                               absl::Time now) {
  const absl::StatusOr<e131::Received> packet = e131::Decode(datagram);
  if (!packet.ok()) return;
  // Bound to any address, it also gets the levels that the host receives.
  if (const auto* page = std::get_if<e131::DiscoveryPacket>(&*packet);
      page != nullptr && page->cid != own_cid_) {
    sources_.OnPacket(*page, from, now);
  }
}

void SacnDiscovery::Tick(absl::Time now) {
  timer_.ArmFor(sources_.Tick(now), now);
}

}  // namespace wsc_server

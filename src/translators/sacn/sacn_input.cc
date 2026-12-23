#include "src/translators/sacn/sacn_input.h"

#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <utility>

#include "absl/log/log.h"
#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"
#include "src/e131/e131.h"
#include "src/outputs/multicast_receiver.h"
#include "src/platform/ip_address.h"

namespace wsc_server {

absl::StatusOr<std::unique_ptr<SacnInput>> SacnInput::Create(
    const asio::any_io_executor& executor, const Clock& clock,
    const SacnInputOptions& options, const Router& router, FramePool& pool) {
  auto input = std::unique_ptr<SacnInput>(
      new SacnInput(asio::make_strand(executor), clock, options, router, pool));
  absl::StatusOr<std::unique_ptr<MulticastReceiver>> socket =
      MulticastReceiver::Create(
          input->strand_,
          {.what = "sACN input",
           .port = options.port,
           .interfaces = options.interfaces},
          [self = input.get()](std::span<const uint8_t> datagram,
                               const Ipv4Address& /*from*/) {
            self->receiver_.OnDatagram(datagram, self->clock_.Now());
            self->Tick();
          });
  if (!socket.ok()) return socket.status();
  input->socket_ = *std::move(socket);
  for (const uint16_t universe : input->bridge_.universes()) {
    input->socket_->Join(e131::MulticastAddress(universe));
  }
  return input;
}

SacnInput::SacnInput(asio::strand<asio::any_io_executor> strand,
                     const Clock& clock, const SacnInputOptions& options,
                     const Router& router, FramePool& pool)
    : strand_(std::move(strand)),
      timer_(strand_, [this] { Tick(); }),
      clock_(clock),
      bridge_(options.routes, router, pool),
      receiver_(bridge_.universes(), options.own_cids, options.max_sources,
                *this) {}

void SacnInput::Tick() {
  const absl::Time now = clock_.Now();
  timer_.ArmFor(receiver_.Tick(now), now);
}

void SacnInput::OnSyncAddress(uint16_t sync_address) {
  // They come from the network: no more than the routes need.
  if (socket_->groups() >= 2 * bridge_.universes().size() + 16) {
    LOG_EVERY_N_SEC(WARNING, 5) << "sACN input: no more multicast groups";
    return;
  }
  socket_->Join(e131::MulticastAddress(sync_address));
}

}  // namespace wsc_server

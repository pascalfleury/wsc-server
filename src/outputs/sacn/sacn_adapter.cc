#include "src/outputs/sacn/sacn_adapter.h"

#include <utility>

#include "absl/status/status.h"
#include "absl/time/time.h"
#include "libwsc_server/asio.h"

namespace wsc_server {

SacnAdapter::SacnAdapter(const asio::any_io_executor& executor,
                         const Clock& clock, SacnConfig config,
                         DatagramSender& sender)
    : strand_(asio::make_strand(executor)),
      timer_(strand_, [this] { Tick(); }),
      clock_(clock),
      streams_(std::move(config), sender) {}

void SacnAdapter::Submit(Message message) {
  asio::post(strand_, [this, message = std::move(message)] {
    const absl::Status status = streams_.Apply(message.source, message.packet);
    Report(message, status);
    if (status.ok()) Tick();
  });
}

void SacnAdapter::RemoveSource(SourceId source) {
  asio::post(strand_, [this, source] {
    streams_.Remove(source);
    Tick();
  });
}

void SacnAdapter::Tick() {
  const absl::Time now = clock_.Now();
  timer_.ArmFor(streams_.Tick(now), now);
}

}  // namespace wsc_server

#ifndef WSC_SERVER_SRC_OUTPUTS_STREAMS_ADAPTER_H_
#define WSC_SERVER_SRC_OUTPUTS_STREAMS_ADAPTER_H_

#include <array>
#include <span>
#include <string>
#include <utility>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/time/time.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "src/metrics/metrics.h"
#include "src/outputs/datagram_sender.h"
#include "src/platform/deadline_timer.h"
#include "src/routing/message.h"
#include "src/routing/output_adapter.h"
#include "src/shaping/policy.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_stream.h"

namespace wsc_server {

// The output adapter of a UDP protocol (sACN, Art-Net, OSC): runs its
// `Streams` on its own strand, with one timer for all streams (DATAPATH.org).
// `Streams` is the protocol's pure logic: built from a `Streams::Config` and
// a DatagramSender, with Apply(SourceId, const wsc::Packet&) -> absl::Status,
// Remove(SourceId) and Tick(absl::Time) -> the next deadline; `kProtocol` is
// its TD protocol and `kModel` its delivery model. Must outlive the
// io_context's run; destroy it only after the io_context has stopped.
template <typename Streams>
class StreamsAdapter final : public OutputAdapter {
 public:
  // Counts into `metrics` under /outputs/<Streams::kName>.
  StreamsAdapter(const asio::any_io_executor& executor, const Clock& clock,
                 typename Streams::Config config, DatagramSender& sender,
                 Metrics& metrics)
      : strand_(asio::make_strand(executor)),
        timer_(strand_, [this] { Tick(); }),
        clock_(clock),
        streams_(std::move(config), sender, metrics),
        applied_(
            metrics.At({"outputs", std::string(Streams::kName), "applied"})),
        rejected_(
            metrics.At({"outputs", std::string(Streams::kName), "rejected"})) {}

  [[nodiscard]] wsc::Protocol protocol() const override {
    return Streams::kProtocol;
  }
  [[nodiscard]] std::span<const wsc::Iface> ifaces() const override {
    return kIfaces;
  }
  [[nodiscard]] DeliveryModel model() const override { return Streams::kModel; }
  [[nodiscard]] bool enabled() const override { return true; }

  void Submit(Message message) override {
    asio::post(strand_, [this, message = std::move(message)] {
      const absl::Status status =
          streams_.Apply(message.source, message.packet);
      (status.ok() ? applied_ : rejected_).Add();
      Report(message, status);
      if (status.ok()) Tick();
    });
  }

  // Runs `change` on the streams, on the strand, then sends what is due.
  void Post(absl::AnyInvocable<void(Streams&, absl::Time now)> change) {
    asio::post(strand_, [this, change = std::move(change)]() mutable {
      change(streams_, clock_.Now());
      Tick();
    });
  }

  // Runs `use` on the strand with each stream.
  void WithStreams(absl::AnyInvocable<void(std::span<const NamedStream>)> use) {
    Post([use = std::move(use)](Streams& streams, absl::Time) mutable {
      use(streams.Named());
    });
  }

  void RemoveSource(SourceId source) override {
    asio::post(strand_, [this, source] {
      streams_.Remove(source);
      Tick();
    });
  }

 private:
  static constexpr std::array<wsc::Iface, 1> kIfaces = {wsc::Iface::kUdp};

  // On the strand: sends what is due and re-arms the timer.
  void Tick() {
    const absl::Time now = clock_.Now();
    timer_.ArmFor(streams_.Tick(now), now);
  }

  asio::strand<asio::any_io_executor> strand_;
  DeadlineTimer timer_;
  const Clock& clock_;
  Streams streams_;
  Counter& applied_;   // packets taken
  Counter& rejected_;  // packets answered with an error
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_STREAMS_ADAPTER_H_

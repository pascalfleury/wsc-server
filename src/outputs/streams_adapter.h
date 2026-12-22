#ifndef WSC_SERVER_SRC_OUTPUTS_STREAMS_ADAPTER_H_
#define WSC_SERVER_SRC_OUTPUTS_STREAMS_ADAPTER_H_

#include <span>
#include <string>
#include <utility>
#include <variant>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "src/metrics/metrics.h"
#include "src/outputs/device_table.h"
#include "src/outputs/network_interfaces.h"
#include "src/platform/deadline_timer.h"
#include "src/routing/message.h"
#include "src/routing/output_adapter.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_stream.h"

namespace wsc_server {

// The output adapter of a protocol (sACN, Art-Net, OSC, MIDI): runs its
// `Streams` on its own strand, with one timer for all streams (DATAPATH.org).
// `Streams` is the protocol's pure logic: built from a `Streams::Config` and
// a `Streams::Sender`, with Apply(SourceId, const wsc::Packet&) ->
// absl::Status, Remove(SourceId) and Tick(absl::Time) -> the next deadline;
// `kProtocols` are its TD protocols and `kIfaces` their interfaces. With
// `kSendsEvents` it ticks after each packet, so that nothing set after an
// event goes out before it; else once for the packets that wait. Must outlive
// the io_context's run; destroy it only after the io_context has stopped.
template <typename Streams>
class StreamsAdapter final : public OutputAdapter {
 public:
  struct Options {
    bool enabled = true;  // off: kOff
    // The networks this server sees; a target outside them is
    // kBetterElsewhere. Null: every target is here. Must outlive the adapter.
    const NetworkInterfaces* networks = nullptr;
    // What DISCOVER lists; null: the adapter takes no queries. Must outlive
    // the adapter.
    const DeviceTable* devices = nullptr;
  };

  // Counts into `metrics` under /outputs/<Streams::kName>.
  StreamsAdapter(const asio::any_io_executor& executor, const Clock& clock,
                 typename Streams::Config config,
                 typename Streams::Sender& sender, Metrics& metrics,
                 Options options = {})
      : strand_(asio::make_strand(executor)),
        timer_(strand_, [this] { Tick(); }),
        clock_(clock),
        sender_(sender),
        options_(options),
        streams_(std::move(config), sender, metrics),
        applied_(
            metrics.At({"outputs", std::string(Streams::kName), "applied"})),
        rejected_(
            metrics.At({"outputs", std::string(Streams::kName), "rejected"})) {}

  [[nodiscard]] std::span<const wsc::Protocol> protocols() const override {
    return Streams::kProtocols;
  }
  [[nodiscard]] std::span<const wsc::Iface> ifaces() const override {
    return Streams::kIfaces;
  }
  [[nodiscard]] Placement Place(const wsc::Packet& packet) const override {
    if (!options_.enabled) return Placement::kOff;
    if (options_.networks != nullptr && !options_.networks->Sees(packet)) {
      return Placement::kBetterElsewhere;
    }
    if constexpr (requires { Streams::Reaches(sender_, packet); }) {
      if (!Streams::Reaches(sender_, packet)) {
        return Placement::kBetterElsewhere;
      }
    }
    return Placement::kHere;
  }

  [[nodiscard]] bool TakesQueries() const override {
    return options_.devices != nullptr;
  }

  void Submit(Message message) override {
    if (std::holds_alternative<wsc::StateQuery>(message.packet.body)) {
      AnswerQuery(message);
      return;
    }
    asio::post(strand_, [this, message = std::move(message)] {
      const absl::Status status =
          streams_.Apply(message.source, message.packet);
      (status.ok() ? applied_ : rejected_).Add();
      Report(message, status);
      // A rejected packet may be applied too (DMX512, unplugged).
      if constexpr (Streams::kSendsEvents) {
        Tick();
      } else if (!tick_posted_) {
        tick_posted_ = true;  // one pass over the streams after a burst
        asio::post(strand_, [this] {
          tick_posted_ = false;
          Tick();
        });
      }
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
  void WithStreams(
      absl::AnyInvocable<void(std::span<UniverseStream* const>)> use) {
    Post([use = std::move(use)](Streams& streams, absl::Time) mutable {
      use(streams.Universes());
    });
  }

  void RemoveSource(SourceId source) override {
    asio::post(strand_, [this, source] {
      streams_.Remove(source);
      Tick();
    });
  }

 private:
  // On any thread: the table has a lock of its own.
  void AnswerQuery(const Message& message) {
    absl::StatusOr<QueryAnswer> answer =
        options_.devices->Answer(message.packet);
    (answer.ok() ? applied_ : rejected_).Add();
    if (answer.ok()) {
      Answer(message, *std::move(answer));
    } else {
      Report(message, answer.status());
    }
  }

  // On the strand: sends what is due and re-arms the timer.
  void Tick() {
    const absl::Time now = clock_.Now();
    timer_.ArmFor(streams_.Tick(now), now);
  }

  asio::strand<asio::any_io_executor> strand_;
  DeadlineTimer timer_;
  const Clock& clock_;
  const typename Streams::Sender& sender_;  // for Place(), thread-safe
  const Options options_;
  Streams streams_;
  bool tick_posted_ = false;  // on the strand
  Counter& applied_;          // packets taken
  Counter& rejected_;         // packets answered with an error
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_STREAMS_ADAPTER_H_

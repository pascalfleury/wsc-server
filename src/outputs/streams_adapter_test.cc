#include "src/outputs/streams_adapter.h"

#include <array>
#include <memory>
#include <string_view>

#include "absl/status/status.h"
#include "absl/time/time.h"
#include "gtest/gtest.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/testing/fake_clock.h"
#include "src/metrics/metrics.h"
#include "src/outputs/datagram_sender.h"
#include "src/routing/message.h"
#include "src/shaping/source_id.h"
#include "testing/fake_datagram_sender.h"

namespace wsc_server {
namespace {

// A protocol that counts its calls.
struct Counts {
  int applied = 0;
  int ticks = 0;
};
template <bool Events>
class CountingStreams {
 public:
  using Config = Counts*;
  using Sender = DatagramSender;
  static constexpr std::array kProtocols = {wsc::Protocol::kSacn};
  static constexpr std::array kIfaces = {wsc::Iface::kUdp};
  static constexpr std::string_view kName = "counting";
  static constexpr bool kSendsEvents = Events;

  CountingStreams(Counts* counts, DatagramSender& /*sender*/,
                  Metrics& /*metrics*/)
      : counts_(*counts) {}
  absl::Status Apply(SourceId /*source*/, const wsc::Packet& /*packet*/) {
    ++counts_.applied;
    return absl::OkStatus();
  }
  void Remove(SourceId /*source*/) {}
  absl::Time Tick(absl::Time /*now*/) {
    ++counts_.ticks;
    return absl::InfiniteFuture();
  }

 private:
  Counts& counts_;
};

template <bool Events>
Counts CountsOfABurst() {
  asio::io_context io;
  const FakeClock clock;
  FakeDatagramSender sender;
  Metrics metrics;
  Counts counts;
  StreamsAdapter<CountingStreams<Events>> adapter(io.get_executor(), clock,
                                                  &counts, sender, metrics);
  for (int i = 0; i < 100; ++i) {
    Message message;
    message.frame = std::make_shared<Frame>(1);
    adapter.Submit(message);
  }
  io.poll();
  return counts;
}

// A tick visits every stream: one per packet would make the work grow with
// the square of the universes.
TEST(StreamsAdapterTest, TicksOnceForTheUniversesOfABurst) {
  const Counts counts = CountsOfABurst<false>();
  EXPECT_EQ(counts.applied, 100);
  EXPECT_EQ(counts.ticks, 1);
}

// A parameter set after a cue must not go out before it.
TEST(StreamsAdapterTest, TicksAfterEachPacketOfAnEventProtocol) {
  const Counts counts = CountsOfABurst<true>();
  EXPECT_EQ(counts.applied, 100);
  EXPECT_EQ(counts.ticks, 100);
}

}  // namespace
}  // namespace wsc_server

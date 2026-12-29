#include "src/outputs/sacn/sacn_streams.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"
#include "src/metrics/metrics.h"
#include "src/outputs/datagram_sender.h"
#include "src/shaping/policy.h"
#include "src/shaping/universe_stream.h"
#include "testing/fake_datagram_sender.h"

namespace wsc_server {
namespace {

using ::testing::Each;
using ::testing::ElementsAre;
using ::testing::Optional;

// Field accessors for a recorded E1.31 data packet (offsets: e131_test.cc).
struct E131View {
  const std::vector<uint8_t>& bytes;

  [[nodiscard]] uint8_t priority() const { return bytes[108]; }
  [[nodiscard]] uint8_t sequence() const { return bytes[111]; }
  [[nodiscard]] uint16_t universe() const {
    return static_cast<uint16_t>((bytes[113] << 8) | bytes[114]);
  }
  [[nodiscard]] std::span<const uint8_t> slots() const {
    return std::span(bytes).subspan(126);
  }
};

E131View View(const FakeDatagramSender::Datagram& d) { return {d.bytes}; }

const Uuid kServerId =
    Uuid::Parse("35797cde-3def-48f8-bb5a-19713477591e").value();
const absl::Time kStart = absl::UnixEpoch();
constexpr std::array<uint8_t, 6> kUnicast = {10, 0, 0, 7, 0x15, 0xC0};
constexpr std::array<uint8_t, 1> kPriority120 = {120};
constexpr SourceId kSource{1};

// A STREAM_CHANNELS packet; the views point into `values`.
wsc::Packet Channels(uint16_t universe, uint16_t start,
                     std::span<const uint8_t> values, bool multicast = false,
                     bool priority = false,
                     std::span<const uint8_t> address = kUnicast) {
  wsc::Packet packet;
  packet.header.id = 1;
  packet.header.flags = wsc::flags::kTransport | wsc::flags::kGateway |
                        (multicast ? wsc::flags::kMulticast : 0);
  packet.body = wsc::StreamChannels{
      .universe = universe, .start_channel = start, .values = values};
  wsc::TransportDescriptor td{.protocol = wsc::Protocol::kSacn,
                              .iface = wsc::Iface::kUdp,
                              .addr_type = wsc::AddrType::kIpv4,
                              .addr_data = address,
                              .params = {}};
  if (priority) td.params.push_back({wsc::ParamKey::kPriority, kPriority120});
  packet.transport = td;
  return packet;
}

class SacnStreamsTest : public testing::Test {
 protected:
  FakeDatagramSender sender_;
  Metrics metrics_;
  SacnStreams streams_{{.cid = SacnCid(kServerId, "main")}, sender_, metrics_};
};

TEST_F(SacnStreamsTest, SendsTheFirstUpdateAtOnceAsAFullUniverse) {
  const std::vector<uint8_t> values(75, 9);
  ASSERT_TRUE(streams_.Apply(kSource, Channels(1, 50, values)).ok());
  streams_.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  const E131View d = View(sender_.sent[0]);
  EXPECT_EQ(sender_.sent[0].to, (Ipv4Endpoint{{10, 0, 0, 7}, 5568}));
  EXPECT_EQ(d.universe(), 1);
  EXPECT_EQ(d.priority(), 100);
  ASSERT_EQ(d.slots().size(), 512u);
  EXPECT_THAT(d.slots().first(49), Each(0));
  EXPECT_THAT(d.slots().subspan(49, 75), Each(9));
}

TEST_F(SacnStreamsTest, SendsAUniverseUnderItsNumberOnTheNetwork) {
  SacnConfig config{.cid = SacnCid(kServerId, "main")};
  config.send_as = UniverseMap({{1, 101}});
  std::vector<uint16_t> asked;  // whose rates
  config.stream.policy = [&asked](uint16_t universe) {
    asked.push_back(universe);
    return UniversePolicy{};
  };
  SacnStreams streams(std::move(config), sender_, metrics_);
  const std::vector<uint8_t> values = {9};
  ASSERT_TRUE(streams.Apply(kSource, Channels(1, 1, values, true)).ok());
  streams.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_EQ(sender_.sent[0].to, (Ipv4Endpoint{{239, 255, 0, 101}, 5568}));
  EXPECT_EQ(View(sender_.sent[0]).universe(), 101);
  EXPECT_THAT(asked, ElementsAre(1));

  // Its levels would mix with those of universe 1.
  EXPECT_THAT(
      wsc::GetErrorCode(streams.Apply(kSource, Channels(101, 1, values))),
      Optional(wsc::ErrorCode::kConfigError));
  EXPECT_TRUE(streams.Apply(kSource, Channels(2, 1, values)).ok());
  EXPECT_EQ(streams.stream_count(), 2u);
}

TEST_F(SacnStreamsTest, PortZeroMeansTheSacnPort) {
  const std::vector<uint8_t> values = {1};
  const std::array<uint8_t, 6> no_port = {10, 0, 0, 7, 0, 0};
  ASSERT_TRUE(
      streams_.Apply(kSource, Channels(1, 1, values, false, false, no_port))
          .ok());
  streams_.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_EQ(sender_.sent[0].to, (Ipv4Endpoint{{10, 0, 0, 7}, 5568}));
}

TEST_F(SacnStreamsTest, MulticastFlagSendsToTheUniverseGroup) {
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(streams_.Apply(kSource, Channels(0x0102, 1, values, true)).ok());
  streams_.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_EQ(sender_.sent[0].to, (Ipv4Endpoint{{239, 255, 1, 2}, 5568}));
}

TEST_F(SacnStreamsTest, UsesThePriorityParam) {
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(
      streams_.Apply(kSource, Channels(1, 1, values, false, true)).ok());
  streams_.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_EQ(View(sender_.sent[0]).priority(), 120);
}

TEST_F(SacnStreamsTest, CoalescesAt44HzAndRepeatsEverySecond) {
  const std::vector<uint8_t> a(4, 1);
  const std::vector<uint8_t> b(4, 2);
  const std::vector<uint8_t> c(4, 3);
  ASSERT_TRUE(streams_.Apply(kSource, Channels(1, 1, a)).ok());
  const absl::Time next = streams_.Tick(kStart);
  EXPECT_EQ(next, kStart + absl::Seconds(1));  // keepalive
  ASSERT_TRUE(streams_.Apply(kSource, Channels(1, 1, b)).ok());
  ASSERT_TRUE(streams_.Apply(kSource, Channels(1, 1, c)).ok());
  EXPECT_EQ(streams_.Tick(kStart + absl::Milliseconds(10)),
            kStart + absl::Seconds(1) / 44);
  streams_.Tick(kStart + absl::Seconds(1) / 44);
  streams_.Tick(kStart + absl::Seconds(1) / 44 + absl::Seconds(1));
  ASSERT_EQ(sender_.sent.size(), 3u);  // a, then c (b coalesced), then c again
  EXPECT_EQ(View(sender_.sent[0]).slots()[0], 1);
  EXPECT_EQ(View(sender_.sent[1]).slots()[0], 3);
  EXPECT_EQ(View(sender_.sent[2]).slots()[0], 3);
  EXPECT_THAT((std::vector<uint8_t>{View(sender_.sent[0]).sequence(),
                                    View(sender_.sent[1]).sequence(),
                                    View(sender_.sent[2]).sequence()}),
              ElementsAre(0, 1, 2));
}

TEST_F(SacnStreamsTest, KeepsUniversesAndDestinationsApart) {
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(streams_.Apply(kSource, Channels(1, 1, values)).ok());
  ASSERT_TRUE(streams_.Apply(kSource, Channels(2, 1, values)).ok());
  ASSERT_TRUE(streams_.Apply(kSource, Channels(1, 1, values, true)).ok());
  EXPECT_EQ(streams_.stream_count(), 3u);
  streams_.Tick(kStart);
  EXPECT_EQ(sender_.sent.size(), 3u);
}

// Streams live on while their last frame is held: clients cannot make
// more of them than the limit.
TEST_F(SacnStreamsTest, RefusesStreamsOverTheLimit) {
  SacnStreams capped({.cid = SacnCid(kServerId, "main"), .max_streams = 2},
                     sender_, metrics_);
  const std::vector<uint8_t> values = {1};
  ASSERT_TRUE(capped.Apply(kSource, Channels(1, 1, values)).ok());
  ASSERT_TRUE(capped.Apply(kSource, Channels(2, 1, values)).ok());
  EXPECT_EQ(wsc::GetErrorCode(capped.Apply(kSource, Channels(3, 1, values))),
            wsc::ErrorCode::kConfigError);
  EXPECT_TRUE(capped.Apply(kSource, Channels(2, 1, values)).ok());
  EXPECT_EQ(capped.stream_count(), 2u);
}

TEST_F(SacnStreamsTest, PartialDmxSendsUpToTheHighestChannel) {
  SacnConfig config{.cid = SacnCid(kServerId, "main")};
  config.stream.policy = [](uint16_t /*universe*/) {
    return UniversePolicy{.rates = DmxRates(), .partial_dmx = true};
  };
  SacnStreams partial(config, sender_, metrics_);
  const std::vector<uint8_t> values(75, 9);
  ASSERT_TRUE(partial.Apply(kSource, Channels(1, 50, values)).ok());
  partial.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_EQ(View(sender_.sent[0]).slots().size(), 124u);
}

TEST_F(SacnStreamsTest, RejectsBadUniversesSlicesAndPriorities) {
  const std::vector<uint8_t> values(4, 1);
  const std::vector<uint8_t> too_long(600, 1);
  EXPECT_THAT(
      wsc::GetErrorCode(streams_.Apply(kSource, Channels(0, 1, values))),
      Optional(wsc::ErrorCode::kValidationFailed));
  EXPECT_THAT(
      wsc::GetErrorCode(streams_.Apply(kSource, Channels(1, 1, too_long))),
      Optional(wsc::ErrorCode::kValidationFailed));
  EXPECT_EQ(streams_.stream_count(), 0u);

  constexpr std::array<uint8_t, 1> kPriority201 = {201};
  wsc::Packet packet = Channels(1, 1, values);
  std::optional<wsc::TransportDescriptor>& td = packet.transport;
  if (!td) FAIL() << "no transport descriptor";
  td->params.push_back({wsc::ParamKey::kPriority, kPriority201});
  EXPECT_THAT(wsc::GetErrorCode(streams_.Apply(kSource, packet)),
              Optional(wsc::ErrorCode::kValidationFailed));
}

TEST_F(SacnStreamsTest, MergesSourcesAndDropsALostOne) {
  constexpr SourceId kOther{2};
  const std::vector<uint8_t> high = {200, 0};
  const std::vector<uint8_t> low = {10, 50};
  ASSERT_TRUE(streams_.Apply(kSource, Channels(1, 1, high)).ok());
  ASSERT_TRUE(streams_.Apply(kOther, Channels(1, 1, low)).ok());
  streams_.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_THAT(View(sender_.sent[0]).slots().first(2), ElementsAre(200, 50));

  streams_.Remove(kSource);
  streams_.Tick(kStart + absl::Seconds(1) / 44);
  ASSERT_EQ(sender_.sent.size(), 2u);
  EXPECT_THAT(View(sender_.sent[1]).slots().first(2), ElementsAre(10, 50));
}

// Without a source a stream holds its levels for ever, unless a user ends it.
TEST_F(SacnStreamsTest, AHeldStreamCanBeEnded) {
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(streams_.Apply(kSource, Channels(1, 1, values)).ok());
  streams_.Tick(kStart);
  ASSERT_FALSE(streams_.Universes().front()->End());  // it has a source
  streams_.Remove(kSource);
  ASSERT_EQ(streams_.stream_count(), 1u);
  ASSERT_TRUE(streams_.Universes().front()->End());
  streams_.Tick(kStart);
  EXPECT_EQ(streams_.stream_count(), 0u);
  ASSERT_EQ(sender_.sent.size(), 4u);
  EXPECT_EQ(sender_.sent[3].bytes[112], e131::kOptionStreamTerminated);
}

TEST_F(SacnStreamsTest, ReleasedStreamSendsThreeTerminationPackets) {
  SacnConfig config{.cid = SacnCid(kServerId, "main")};
  config.stream.loss_action = LossAction::kRelease;
  SacnStreams releasing(config, sender_, metrics_);
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(releasing.Apply(kSource, Channels(1, 1, values)).ok());
  releasing.Tick(kStart);
  releasing.Remove(kSource);
  EXPECT_EQ(releasing.stream_count(), 0u);
  ASSERT_EQ(sender_.sent.size(), 4u);
  for (size_t i = 1; i < 4; ++i) {
    EXPECT_EQ(sender_.sent[i].bytes[112], e131::kOptionStreamTerminated);
    EXPECT_EQ(View(sender_.sent[i]).sequence(), i);
  }
  EXPECT_EQ(releasing.Tick(kStart + absl::Seconds(5)), absl::InfiniteFuture());
}

// The universe discovery packets among those sent, decoded.
std::vector<e131::DiscoveryPacket> Announced(const FakeDatagramSender& sender) {
  std::vector<e131::DiscoveryPacket> pages;
  for (const auto& datagram : sender.sent) {
    const auto packet = e131::Decode(datagram.bytes);
    if (!packet.ok()) continue;
    if (const auto* page = std::get_if<e131::DiscoveryPacket>(&*packet)) {
      EXPECT_EQ(datagram.to, (Ipv4Endpoint{{239, 255, 250, 214}, 5568}));
      pages.push_back(*page);
    }
  }
  return pages;
}

TEST_F(SacnStreamsTest, AnnouncesItsMulticastUniversesEvery10Seconds) {
  EXPECT_EQ(streams_.Tick(kStart), absl::InfiniteFuture());
  const std::vector<uint8_t> values = {1};
  ASSERT_TRUE(streams_.Apply(kSource, Channels(7, 1, values, true)).ok());
  ASSERT_TRUE(streams_.Apply(kSource, Channels(3, 1, values, true)).ok());
  ASSERT_TRUE(streams_.Apply(kSource, Channels(5, 1, values)).ok());  // unicast
  streams_.Tick(kStart);
  streams_.Tick(kStart + absl::Seconds(9));
  EXPECT_TRUE(Announced(sender_).empty());

  streams_.Tick(kStart + absl::Seconds(10));
  streams_.Tick(kStart + absl::Seconds(19));
  const std::vector<e131::DiscoveryPacket> pages = Announced(sender_);
  ASSERT_EQ(pages.size(), 1u);
  EXPECT_EQ(pages[0].cid, SacnCid(kServerId, "main"));
  EXPECT_EQ(pages[0].source_name, "wsc-server");
  EXPECT_EQ(pages[0].page, 0);
  EXPECT_EQ(pages[0].last_page, 0);
  EXPECT_THAT(pages[0].universes, ElementsAre(3, 7));
  streams_.Tick(kStart + absl::Seconds(20));
  EXPECT_EQ(Announced(sender_).size(), 2u);
}

TEST_F(SacnStreamsTest, AnnouncesNothingForUnicastOnly) {
  const std::vector<uint8_t> values = {1};
  ASSERT_TRUE(streams_.Apply(kSource, Channels(5, 1, values)).ok());
  streams_.Tick(kStart);
  streams_.Tick(kStart + absl::Seconds(10));
  EXPECT_TRUE(Announced(sender_).empty());
}

TEST_F(SacnStreamsTest, AnnouncesManyUniversesInPages) {
  const std::vector<uint8_t> values = {1};
  for (uint16_t universe = 1; universe <= 513; ++universe) {
    ASSERT_TRUE(
        streams_.Apply(kSource, Channels(universe, 1, values, true)).ok());
  }
  streams_.Tick(kStart);
  streams_.Tick(kStart + absl::Seconds(10));
  const std::vector<e131::DiscoveryPacket> pages = Announced(sender_);
  ASSERT_EQ(pages.size(), 2u);
  EXPECT_EQ(pages[0].universes.size(), 512u);
  EXPECT_EQ(pages[0].last_page, 1);
  EXPECT_EQ(pages[1].page, 1);
  EXPECT_THAT(pages[1].universes, ElementsAre(513));
}

TEST(SacnCidTest, IsStablePerServerAndOutput) {
  EXPECT_EQ(SacnCid(kServerId, "main"), SacnCid(kServerId, "main"));
  EXPECT_NE(SacnCid(kServerId, "main"), SacnCid(kServerId, "backup"));
  EXPECT_EQ(SacnCid(kServerId, "main"),
            Uuid::FromName(kServerId, "sacn-output/main"));
}

}  // namespace
}  // namespace wsc_server

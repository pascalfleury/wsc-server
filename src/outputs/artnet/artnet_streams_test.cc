#include "src/outputs/artnet/artnet_streams.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/value.h"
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

// Field accessors for a recorded ArtDmx packet (offsets: artnet_test.cc).
struct ArtDmxView {
  const std::vector<uint8_t>& bytes;

  [[nodiscard]] uint16_t op_code() const {
    return static_cast<uint16_t>(bytes[8] | (bytes[9] << 8));
  }
  [[nodiscard]] uint8_t sequence() const { return bytes[12]; }
  [[nodiscard]] uint16_t port_address() const {
    return static_cast<uint16_t>(bytes[14] | (bytes[15] << 8));
  }
  [[nodiscard]] std::span<const uint8_t> slots() const {
    return std::span(bytes).subspan(18);
  }
};

ArtDmxView View(const FakeDatagramSender::Datagram& d) { return {d.bytes}; }

const absl::Time kStart = absl::UnixEpoch();
const absl::Duration kNodeTimeout = NodeTimeout(absl::Milliseconds(2500));
constexpr std::array<uint8_t, 6> kUnicast = {10, 0, 0, 9, 0x19, 0x36};
constexpr std::array<uint8_t, 1> kPriority120 = {120};
constexpr SourceId kSource{1};
constexpr uint16_t kOpDmx = 0x5000;
constexpr uint16_t kOpSync = 0x5200;

// A STREAM_CHANNELS packet; the views point into `values`.
wsc::Packet Channels(uint16_t universe, uint16_t start,
                     std::span<const uint8_t> values, bool broadcast = false,
                     bool priority = false,
                     std::span<const uint8_t> address = kUnicast) {
  wsc::Packet packet;
  packet.header.id = 1;
  packet.header.flags = wsc::flags::kTransport | wsc::flags::kGateway |
                        (broadcast ? wsc::flags::kMulticast : 0);
  packet.body = wsc::StreamChannels{
      .universe = universe, .start_channel = start, .values = values};
  wsc::TransportDescriptor td{.protocol = wsc::Protocol::kArtNet,
                              .iface = wsc::Iface::kUdp,
                              .addr_type = wsc::AddrType::kIpv4,
                              .addr_data = address,
                              .params = {}};
  if (priority) td.params.push_back({wsc::ParamKey::kPriority, kPriority120});
  packet.transport = td;
  return packet;
}

wsc::Packet Timecode(uint8_t seconds, uint8_t frames, uint8_t rate = 25,
                     bool broadcast = false) {
  wsc::Packet packet = Channels(0, 1, {}, broadcast);
  packet.body = wsc::StreamTimecode{.hours = 1,
                                    .minutes = 2,
                                    .seconds = seconds,
                                    .frames = frames,
                                    .rate = rate};
  return packet;
}

const Ipv4Endpoint kLan{.address = {192, 168, 1, 255}, .port = 6454};
const Ipv4Endpoint kArtNetLan{.address = {2, 255, 255, 255}, .port = 6454};

class ArtNetStreamsTest : public testing::Test {
 protected:
  static ArtNetConfig Config(bool strict = false) {
    ArtNetConfig config;
    config.strict = strict;
    config.broadcast = {kLan, kArtNetLan};
    return config;
  }

  FakeDatagramSender sender_;
  Metrics metrics_;
  ArtNetStreams streams_{Config(), sender_, metrics_};
};

TEST_F(ArtNetStreamsTest, SendsTheFirstUpdateAtOnceAsAFullUniverse) {
  const std::vector<uint8_t> values(75, 9);
  ASSERT_TRUE(streams_.Apply(kSource, Channels(0x0123, 50, values)).ok());
  streams_.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  const ArtDmxView d = View(sender_.sent[0]);
  EXPECT_EQ(sender_.sent[0].to, (Ipv4Endpoint{{10, 0, 0, 9}, 6454}));
  EXPECT_EQ(d.op_code(), kOpDmx);
  EXPECT_EQ(d.port_address(), 0x0123);  // the WSC universe as-is
  EXPECT_EQ(d.sequence(), 1);
  ASSERT_EQ(d.slots().size(), 512u);
  EXPECT_THAT(d.slots().first(49), Each(0));
  EXPECT_THAT(d.slots().subspan(49, 75), Each(9));
}

TEST_F(ArtNetStreamsTest, SendsAUniverseUnderItsNumberOnTheNetwork) {
  ArtNetConfig config = Config(/*strict=*/true);
  config.send_as = UniverseMap({{1, 0}, {2, 1}});
  ArtNetStreams streams(config, sender_, metrics_);
  const std::vector<uint8_t> values = {9};
  // The nodes know only the number on the network.
  streams.OnPollReply({.ip = {10, 0, 0, 5}, .port_addresses = {0}}, kStart);
  ASSERT_TRUE(streams.Apply(kSource, Channels(1, 1, values, true)).ok());
  streams.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_EQ(sender_.sent[0].to, (Ipv4Endpoint{{10, 0, 0, 5}, 6454}));
  EXPECT_EQ(View(sender_.sent[0]).port_address(), 0);

  // Its levels would mix with those of universe 1.
  EXPECT_EQ(wsc::GetErrorCode(streams.Apply(kSource, Channels(0, 1, values))),
            wsc::ErrorCode::kConfigError);
  EXPECT_TRUE(streams.Apply(kSource, Channels(3, 1, values)).ok());
}

TEST_F(ArtNetStreamsTest, PortZeroMeansTheArtNetPort) {
  const std::vector<uint8_t> values = {1};
  const std::array<uint8_t, 6> no_port = {10, 0, 0, 9, 0, 0};
  ASSERT_TRUE(
      streams_.Apply(kSource, Channels(1, 1, values, false, false, no_port))
          .ok());
  streams_.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_EQ(sender_.sent[0].to, (Ipv4Endpoint{{10, 0, 0, 9}, 6454}));
}

TEST_F(ArtNetStreamsTest, RefusesStreamsOverTheLimit) {
  ArtNetConfig config = Config();
  config.max_streams = 1;
  ArtNetStreams capped(config, sender_, metrics_);
  const std::vector<uint8_t> values = {1};
  ASSERT_TRUE(capped.Apply(kSource, Channels(1, 1, values)).ok());
  EXPECT_EQ(wsc::GetErrorCode(capped.Apply(kSource, Channels(2, 1, values))),
            wsc::ErrorCode::kConfigError);
  EXPECT_EQ(capped.stream_count(), 1u);
}

TEST_F(ArtNetStreamsTest, MulticastFlagBroadcastsOnEveryInterface) {
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(streams_.Apply(kSource, Channels(0, 1, values, true)).ok());
  streams_.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 2u);
  EXPECT_EQ(sender_.sent[0].to, kLan);
  EXPECT_EQ(sender_.sent[1].to, kArtNetLan);
  EXPECT_EQ(View(sender_.sent[0]).port_address(), 0);
}

TEST_F(ArtNetStreamsTest, StrictSendsMulticastOnlyToSubscribers) {
  ArtNetStreams strict(Config(true), sender_, metrics_);
  strict.OnPollReply(
      {.ip = {10, 0, 0, 1}, .bind_index = 1, .port_addresses = {5, 7}}, kStart);
  strict.OnPollReply(
      {.ip = {10, 0, 0, 1}, .bind_index = 2, .port_addresses = {9}}, kStart);
  strict.OnPollReply(
      {.ip = {10, 0, 0, 2}, .bind_index = 0, .port_addresses = {7}}, kStart);
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(strict.Apply(kSource, Channels(7, 1, values, true)).ok());
  strict.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 2u);
  std::vector<Ipv4Endpoint> to = {sender_.sent[0].to, sender_.sent[1].to};
  EXPECT_THAT(
      to, ::testing::UnorderedElementsAre(Ipv4Endpoint{{10, 0, 0, 1}, 6454},
                                          Ipv4Endpoint{{10, 0, 0, 2}, 6454}));
}

TEST_F(ArtNetStreamsTest, StrictSendsNothingWithoutSubscribers) {
  ArtNetConfig config = Config(true);
  config.sync = true;
  ArtNetStreams strict(config, sender_, metrics_);
  strict.OnPollReply(
      {.ip = {10, 0, 0, 1}, .bind_index = 0, .port_addresses = {5}}, kStart);
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(strict.Apply(kSource, Channels(7, 1, values, true)).ok());
  strict.Tick(kStart);
  EXPECT_TRUE(sender_.sent.empty());  // no ArtDmx, so no ArtSync either
}

TEST_F(ArtNetStreamsTest, StrictForgetsNodesThatStopAnswering) {
  ArtNetStreams strict(Config(true), sender_, metrics_);
  strict.OnPollReply(
      {.ip = {10, 0, 0, 1}, .bind_index = 0, .port_addresses = {7}}, kStart);
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(strict.Apply(kSource, Channels(7, 1, values, true)).ok());
  strict.Tick(kStart + kNodeTimeout);
  EXPECT_EQ(sender_.sent.size(), 1u);
  strict.Tick(kStart + kNodeTimeout + absl::Seconds(1));
  EXPECT_EQ(sender_.sent.size(), 1u);  // the keepalive found no subscriber
}

// The next poll may still be as far away as when the node answered.
TEST_F(ArtNetStreamsTest, AShorterPollIntervalKeepsTheNodes) {
  class : public Value<absl::Duration> {
   public:
    [[nodiscard]] absl::Duration Get() const override { return interval; }
    absl::Duration interval = absl::Seconds(10);
  } setting;
  ArtNetConfig config = Config(true);
  config.poll_interval = setting;
  ArtNetStreams strict(config, sender_, metrics_);
  strict.OnPollReply(
      {.ip = {10, 0, 0, 1}, .bind_index = 0, .port_addresses = {7}}, kStart);
  setting.interval = absl::Seconds(1);
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(strict.Apply(kSource, Channels(7, 1, values, true)).ok());
  strict.Tick(kStart + absl::Seconds(9));
  EXPECT_EQ(sender_.sent.size(), 1u);
}

// The IDs of the nodes in the table.
std::vector<std::string> Ids(const DeviceTable& table) {
  std::vector<std::string> ids;
  for (const auto& entry : table.Entries()) ids.push_back(entry["id"]);
  return ids;
}

TEST_F(ArtNetStreamsTest, LeavesOutNodesOverTheLimit) {
  DeviceTable table("artnet", {}, nullptr);
  ArtNetConfig config = Config();
  config.max_nodes = 2;
  config.devices = &table;
  ArtNetStreams capped(config, sender_, metrics_);
  for (const uint8_t host : {uint8_t{1}, uint8_t{2}, uint8_t{3}}) {
    capped.OnPollReply({.ip = {10, 0, 0, host}, .port_addresses = {1}}, kStart);
  }
  EXPECT_THAT(Ids(table), ElementsAre("10.0.0.1/0", "10.0.0.2/0"));
  // Once the others fall silent, a new one is kept.
  capped.OnPollReply({.ip = {10, 0, 0, 3}, .port_addresses = {1}},
                     kStart + kNodeTimeout + absl::Seconds(1));
  EXPECT_THAT(Ids(table), ElementsAre("10.0.0.3/0"));
}

TEST_F(ArtNetStreamsTest, ListsTheNodesThatAnswer) {
  DeviceTable table("artnet", {}, nullptr);
  ArtNetConfig config = Config();
  config.devices = &table;
  ArtNetStreams streams(config, sender_, metrics_);
  EXPECT_EQ(streams.Tick(kStart), absl::InfiniteFuture());
  streams.OnPollReply(
      {.ip = {10, 0, 0, 2},
       .bind_index = 1,
       .port_addresses = {3, 4},
       .ports = {{.number = 1, .output = 3}, {.number = 2, .input = 4}},
       .short_name = "Dim",
       .long_name = "Dimmer room",
       .mac = {2, 3, 4, 5, 6, 0xAB},
       .firmware = 258,
       .oem = 0x1234,
       .esta = 0x6574,
       .rdm = true},
      kStart);
  EXPECT_EQ(table.Entries(), config::Json::parse(R"([{
      "protocol": "artnet", "id": "10.0.0.2/1", "name": "Dimmer room",
      "address": {"ip": "10.0.0.2", "bind_index": 1},
      "details": {"short_name": "Dim", "mac": "02:03:04:05:06:ab",
                  "ports": [{"port": 1, "output": 3}, {"port": 2, "input": 4}],
                  "rdm": true, "firmware": 258, "oem": "1234",
                  "esta": "6574"}}])"));
  // Without a stream, the tick that forgets it is still asked for.
  const absl::Time next = streams.Tick(kStart);
  EXPECT_LE(next, kStart + kNodeTimeout + absl::Seconds(1));
  EXPECT_EQ(table.Entries().size(), 1u);
  EXPECT_EQ(streams.Tick(next), absl::InfiniteFuture());
  EXPECT_EQ(table.Entries().size(), 0u);
}

TEST_F(ArtNetStreamsTest, SequenceRunsFrom1To255AndSkips0) {
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(streams_.Apply(kSource, Channels(1, 1, values)).ok());
  absl::Time now = kStart;
  for (int i = 0; i < 256; ++i) {
    streams_.Tick(now);
    now += absl::Seconds(1);  // keepalive: one packet per tick
  }
  ASSERT_EQ(sender_.sent.size(), 256u);
  EXPECT_EQ(View(sender_.sent[0]).sequence(), 1);
  EXPECT_EQ(View(sender_.sent[254]).sequence(), 255);
  EXPECT_EQ(View(sender_.sent[255]).sequence(), 1);
}

TEST_F(ArtNetStreamsTest, PartialDmxPadsAnOddLength) {
  ArtNetConfig config;
  config.stream.policy = [](uint16_t /*universe*/) {
    return UniversePolicy{.rates = DmxRates(), .partial_dmx = true};
  };
  ArtNetStreams partial(config, sender_, metrics_);
  const std::vector<uint8_t> values(3, 9);
  ASSERT_TRUE(partial.Apply(kSource, Channels(1, 1, values)).ok());
  partial.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_THAT(View(sender_.sent[0]).slots(), ElementsAre(9, 9, 9, 0));
}

TEST_F(ArtNetStreamsTest, SyncFollowsEachRoundThatSentData) {
  ArtNetConfig config = Config();
  config.sync = true;
  ArtNetStreams synced(config, sender_, metrics_);
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(synced.Apply(kSource, Channels(1, 1, values)).ok());
  ASSERT_TRUE(synced.Apply(kSource, Channels(2, 1, values)).ok());
  synced.Tick(kStart);
  synced.Tick(kStart + absl::Milliseconds(1));  // nothing due: no ArtSync
  ASSERT_EQ(sender_.sent.size(), 4u);
  EXPECT_EQ(View(sender_.sent[0]).op_code(), kOpDmx);
  EXPECT_EQ(View(sender_.sent[1]).op_code(), kOpDmx);
  EXPECT_EQ(View(sender_.sent[2]).op_code(), kOpSync);
  EXPECT_EQ(sender_.sent[2].to, kLan);
  EXPECT_EQ(View(sender_.sent[3]).op_code(), kOpSync);
  EXPECT_EQ(sender_.sent[3].to, kArtNetLan);
}

TEST_F(ArtNetStreamsTest, NoSyncUnlessConfigured) {
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(streams_.Apply(kSource, Channels(1, 1, values)).ok());
  streams_.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_EQ(View(sender_.sent[0]).op_code(), kOpDmx);
}

TEST_F(ArtNetStreamsTest, SendsEachTimeOfATimecodeOnce) {
  ASSERT_TRUE(streams_.Apply(kSource, Timecode(3, 4)).ok());
  EXPECT_EQ(streams_.Tick(kStart), absl::InfiniteFuture());  // no repeats
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_EQ(sender_.sent[0].to, (Ipv4Endpoint{{10, 0, 0, 9}, 6454}));
  EXPECT_EQ(View(sender_.sent[0]).op_code(), 0x9700);
  EXPECT_THAT(std::span(sender_.sent[0].bytes).subspan(14),
              ElementsAre(4, 3, 2, 1, 1));  // frames first; 25 fps
  EXPECT_EQ(streams_.stream_count(), 0u);

  ASSERT_TRUE(streams_.Apply(kSource, Timecode(3, 4)).ok());  // stands still
  streams_.Tick(kStart + absl::Seconds(5));
  EXPECT_EQ(sender_.sent.size(), 1u);
  ASSERT_TRUE(streams_.Apply(kSource, Timecode(3, 5)).ok());
  streams_.Tick(kStart + absl::Seconds(5));
  EXPECT_EQ(sender_.sent.size(), 2u);
}

TEST_F(ArtNetStreamsTest, SendsTimecodeOf60FpsAt30) {
  for (const uint8_t frame : {uint8_t{58}, uint8_t{59}}) {
    ASSERT_TRUE(streams_.Apply(kSource, Timecode(3, frame, 60)).ok());
    streams_.Tick(kStart);
  }
  ASSERT_EQ(sender_.sent.size(), 1u);  // both are frame 29
  EXPECT_THAT(std::span(sender_.sent[0].bytes).subspan(14),
              ElementsAre(29, 3, 2, 1, 3));
  EXPECT_THAT(wsc::GetErrorCode(streams_.Apply(kSource, Timecode(3, 1, 50))),
              Optional(wsc::ErrorCode::kValidationFailed));
}

// Nobody subscribes to timecode, so strict mode broadcasts it too.
TEST_F(ArtNetStreamsTest, BroadcastsTimecodeWithTheMulticastFlag) {
  ArtNetStreams strict(Config(true), sender_, metrics_);
  for (ArtNetStreams* streams : {&streams_, &strict}) {
    sender_.sent.clear();
    ASSERT_TRUE(streams->Apply(kSource, Timecode(3, 4, 25, true)).ok());
    streams->Tick(kStart);
    ASSERT_EQ(sender_.sent.size(), 2u);
    EXPECT_EQ(sender_.sent[0].to, kLan);
    EXPECT_EQ(sender_.sent[1].to, kArtNetLan);
  }
}

TEST_F(ArtNetStreamsTest, OneSourceSendsTimecodeToAnAddress) {
  constexpr SourceId kOther{2};
  ArtNetConfig config = Config();
  config.max_streams = 1;
  ArtNetStreams streams(config, sender_, metrics_);
  ASSERT_TRUE(streams.Apply(kSource, Timecode(3, 4)).ok());
  EXPECT_THAT(wsc::GetErrorCode(streams.Apply(kOther, Timecode(9, 9))),
              Optional(wsc::ErrorCode::kConfigError));
  // One address more than the limit.
  EXPECT_THAT(
      wsc::GetErrorCode(streams.Apply(kSource, Timecode(3, 4, 25, true))),
      Optional(wsc::ErrorCode::kConfigError));
  streams.Remove(kSource);
  streams.Tick(kStart);
  EXPECT_TRUE(sender_.sent.empty());  // its last time goes with it
  EXPECT_TRUE(streams.Apply(kOther, Timecode(9, 9)).ok());
}

TEST_F(ArtNetStreamsTest, RejectsBadUniversesAndDestinations) {
  const std::vector<uint8_t> values(4, 1);
  EXPECT_THAT(
      wsc::GetErrorCode(streams_.Apply(kSource, Channels(0x8000, 1, values))),
      Optional(wsc::ErrorCode::kValidationFailed));
  wsc::Packet no_address = Channels(1, 1, values);
  if (!no_address.transport) FAIL() << "no transport descriptor";
  no_address.transport->addr_type = wsc::AddrType::kNone;
  no_address.transport->addr_data = {};
  EXPECT_THAT(wsc::GetErrorCode(streams_.Apply(kSource, no_address)),
              Optional(wsc::ErrorCode::kValidationFailed));
  wsc::Packet no_transport = Channels(1, 1, values);
  no_transport.transport.reset();
  EXPECT_THAT(wsc::GetErrorCode(streams_.Apply(kSource, no_transport)),
              Optional(wsc::ErrorCode::kValidationFailed));
  EXPECT_EQ(streams_.stream_count(), 0u);
}

TEST_F(ArtNetStreamsTest, MergesByPriorityAndDropsALostSource) {
  constexpr SourceId kOther{2};
  const std::vector<uint8_t> high = {10, 0};
  const std::vector<uint8_t> low = {200, 50};
  ASSERT_TRUE(streams_.Apply(kSource, Channels(1, 1, high, false, true)).ok());
  ASSERT_TRUE(streams_.Apply(kOther, Channels(1, 1, low)).ok());
  streams_.Tick(kStart);
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_THAT(View(sender_.sent[0]).slots().first(2), ElementsAre(10, 0));

  streams_.Remove(kSource);
  streams_.Tick(kStart + absl::Seconds(1) / 44);
  ASSERT_EQ(sender_.sent.size(), 2u);
  EXPECT_THAT(View(sender_.sent[1]).slots().first(2), ElementsAre(200, 50));
}

TEST_F(ArtNetStreamsTest, ReleasedStreamStops) {
  ArtNetConfig config;
  config.stream.loss_action = LossAction::kRelease;
  ArtNetStreams releasing(config, sender_, metrics_);
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(releasing.Apply(kSource, Channels(1, 1, values)).ok());
  releasing.Tick(kStart);
  releasing.Remove(kSource);
  EXPECT_EQ(releasing.stream_count(), 0u);
  EXPECT_EQ(releasing.Tick(kStart + absl::Seconds(5)), absl::InfiniteFuture());
  EXPECT_EQ(sender_.sent.size(), 1u);
}

TEST_F(ArtNetStreamsTest, ReportsWhenTheFirstStreamStartsAndTheLastEnds) {
  std::vector<bool> reported;
  ArtNetConfig config = Config();
  config.stream.loss_action = LossAction::kRelease;
  config.on_active = [&reported](bool active) { reported.push_back(active); };
  ArtNetStreams streams(config, sender_, metrics_);
  const std::vector<uint8_t> values(4, 1);
  ASSERT_TRUE(streams.Apply(kSource, Channels(1, 1, values)).ok());
  ASSERT_TRUE(streams.Apply(kSource, Channels(2, 1, values)).ok());
  EXPECT_THAT(reported, ElementsAre(true));
  streams.Remove(kSource);
  EXPECT_THAT(reported, ElementsAre(true, false));
  EXPECT_FALSE(streams.Apply(kSource, Channels(0x8000, 1, values)).ok());
  EXPECT_THAT(reported, ElementsAre(true, false));  // no stream, no report
}

}  // namespace
}  // namespace wsc_server

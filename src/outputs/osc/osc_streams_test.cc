#include "src/outputs/osc/osc_streams.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/address.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/testing/fake_clock.h"
#include "libwsc_server/testing/fake_reply_sink.h"
#include "src/common/address_pattern.h"
#include "src/metrics/metrics.h"
#include "src/osc/osc.h"
#include "src/outputs/datagram_sender.h"
#include "src/outputs/osc/osc_adapter.h"
#include "src/outputs/osc/osc_map.h"
#include "src/routing/message.h"
#include "src/shaping/policy.h"
#include "src/shaping/source_id.h"
#include "testing/captured_log.h"
#include "testing/fake_datagram_sender.h"
#include "testing/fake_value.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::HasSubstr;
using ::testing::IsEmpty;
using wsc::Segment;

constexpr SourceId kConsole{1};
constexpr SourceId kOther{2};
const absl::Time kStart = absl::UnixEpoch();
constexpr Ipv4Endpoint kDevice = {.address = {10, 0, 0, 5}, .port = 8000};

const std::vector<Segment> kCue42 = {Segment::Token(0x01), Segment::Token(0x19),
                                     Segment::Index(42)};
const std::vector<Segment> kIntensity2 = {
    Segment::Token(0x01), Segment::Token(0x10), Segment::Index(2),
    Segment::Token(0x40)};
const std::vector<Segment> kFog = {Segment::Token(0x05), Segment::Token(0x1E),
                                   Segment::Index(1), Segment::Token(0xC0)};

// A packet with the bytes its views point to.
struct Built {
  std::vector<uint8_t> address = std::vector<uint8_t>(600);
  std::vector<uint8_t> value;
  std::array<uint8_t, 6> to{};
  wsc::Packet packet;
};

std::unique_ptr<Built> Build(const std::vector<Segment>& segments,
                             const Ipv4Endpoint& to) {
  auto built = std::make_unique<Built>();
  const absl::StatusOr<size_t> size =
      wsc::EncodeAddress(segments, built->address);
  EXPECT_TRUE(size.ok()) << size.status();
  built->address.resize(size.value_or(0));
  const auto& ip = to.address;
  built->to = {ip[0],
               ip[1],
               ip[2],
               ip[3],
               static_cast<uint8_t>(to.port >> 8),
               static_cast<uint8_t>(to.port & 0xFF)};
  built->packet.header = {
      .flags = wsc::flags::kTransport | wsc::flags::kGateway, .id = 1};
  built->packet.transport =
      wsc::TransportDescriptor{.protocol = wsc::Protocol::kOsc,
                               .iface = wsc::Iface::kUdp,
                               .addr_type = wsc::AddrType::kIpv4,
                               .addr_data = built->to,
                               .params = {}};
  return built;
}

std::unique_ptr<Built> Cue(const std::vector<Segment>& segments,
                           wsc::CueAction action = wsc::CueAction::kStart,
                           const Ipv4Endpoint& to = kDevice) {
  auto built = Build(segments, to);
  built->packet.body =
      wsc::ControlCue{.address = built->address, .action = action};
  return built;
}

std::unique_ptr<Built> Param(const std::vector<Segment>& segments,
                             uint8_t value, const Ipv4Endpoint& to = kDevice) {
  auto built = Build(segments, to);
  built->value = {value};
  built->packet.body = wsc::ControlParam{.address = built->address,
                                         .type = wsc::ValueType::kU8,
                                         .value = built->value};
  return built;
}

OscMapping Mapping(std::string_view address, bool cue, std::string path) {
  return {.address = AddressPattern::Parse(address).value(),
          .destination = std::nullopt,
          .cue = cue,
          .action = std::nullopt,
          .path = std::move(path),
          .type = std::nullopt,
          .on_loss = std::nullopt};
}

std::vector<uint8_t> Osc(std::string_view path,
                         const std::optional<osc::Argument>& argument = {}) {
  std::vector<uint8_t> out;
  osc::Encode(path, argument, out);
  return out;
}

const RateLimits kNoLimit = {.min_send_interval = absl::ZeroDuration(),
                             .keepalive_interval = absl::ZeroDuration()};

class OscStreamsTest : public testing::Test {
 protected:
  // Applies the packet and sends what is due at `now`.
  absl::Status Apply(OscStreams& streams, const std::unique_ptr<Built>& built,
                     absl::Time now = kStart, SourceId source = kConsole) {
    const absl::Status status = streams.Apply(source, built->packet);
    streams.Tick(now);
    return status;
  }
  std::vector<std::vector<uint8_t>> TakeSent() {
    std::vector<std::vector<uint8_t>> bytes;
    bytes.reserve(sender_.sent.size());
    for (const auto& datagram : sender_.sent) bytes.push_back(datagram.bytes);
    sender_.sent.clear();
    return bytes;
  }

  FakeDatagramSender sender_;
  Metrics metrics_;
};

TEST_F(OscStreamsTest, FallsBackToTheAddressWithSlashes) {
  OscStreams streams({.map = {}, .rates = kNoLimit}, sender_, metrics_);
  ASSERT_TRUE(Apply(streams, Cue(kCue42)).ok());
  ASSERT_TRUE(Apply(streams, Cue(kCue42, wsc::CueAction::kStop)).ok());
  ASSERT_TRUE(Apply(streams, Param(kIntensity2, 128)).ok());
  ASSERT_EQ(sender_.sent.size(), 3u);
  EXPECT_EQ(sender_.sent[0].to, kDevice);
  EXPECT_THAT(
      TakeSent(),
      ElementsAre(Osc("/lighting/cue/42/START"), Osc("/lighting/cue/42/STOP"),
                  Osc("/lighting/layer/2/intensity", int32_t{128})));
}

// F-17
TEST_F(OscStreamsTest, IgnoresMulticastWithAWarning) {
  OscStreams streams({}, sender_, metrics_);
  const auto cue = Cue(kCue42);
  cue->packet.header.flags |= wsc::flags::kMulticast;
  const CapturedLog log;
  ASSERT_TRUE(Apply(streams, cue).ok());
  EXPECT_THAT(TakeSent(), ElementsAre(Osc("/lighting/cue/42/START")));
  EXPECT_THAT(log.messages(), ElementsAre(HasSubstr("OSC has no multicast")));
}

TEST_F(OscStreamsTest, UsesTheFirstEntryThatMatches) {
  OscMapping stop = Mapping("lighting.cue.INDEX", true, "/eos/key/stop");
  stop.action = wsc::CueAction::kStop;
  OscMapping elsewhere = Mapping("lighting.cue.INDEX", true, "/qlab/{index}");
  constexpr Ipv4Endpoint kQlab = {.address = {10, 0, 0, 9}, .port = 53000};
  elsewhere.destination = kQlab;
  OscMapping level =
      Mapping("lighting.layer.INDEX.intensity", false, "/eos/sub/{index}");
  level.type = OscType::kFloat32;
  OscStreams streams(
      {.map = {stop, elsewhere,
               Mapping("lighting.cue.INDEX", true, "/eos/cue/{index}/fire"),
               level},
       .rates = kNoLimit},
      sender_, metrics_);

  ASSERT_TRUE(Apply(streams, Cue(kCue42)).ok());
  ASSERT_TRUE(Apply(streams, Cue(kCue42, wsc::CueAction::kStop)).ok());
  ASSERT_TRUE(Apply(streams, Cue(kCue42, wsc::CueAction::kStart, kQlab)).ok());
  ASSERT_TRUE(Apply(streams, Param(kIntensity2, 128)).ok());
  EXPECT_THAT(TakeSent(),
              ElementsAre(Osc("/eos/cue/42/fire"), Osc("/eos/key/stop"),
                          Osc("/qlab/42"), Osc("/eos/sub/2", 128.0F)));
}

TEST_F(OscStreamsTest, ReducesAParameterAndDelaysCues) {
  OscStreams streams({}, sender_, metrics_);
  for (uint8_t value = 1; value <= 3; ++value) {
    ASSERT_TRUE(Apply(streams, Param(kIntensity2, value)).ok());
    ASSERT_TRUE(Apply(streams, Cue(kCue42, wsc::CueAction::kStart,
                                   {.address = {10, 0, 0, 6}, .port = 8000}))
                    .ok());
  }
  const auto cue = Osc("/lighting/cue/42/START");
  EXPECT_THAT(TakeSent(),
              ElementsAre(Osc("/lighting/layer/2/intensity", int32_t{1}), cue));
  const absl::Duration interval = absl::Milliseconds(4);  // 250 Hz
  EXPECT_EQ(streams.Tick(kStart), kStart + interval);
  EXPECT_EQ(streams.Tick(kStart + interval), kStart + 2 * interval);
  EXPECT_THAT(TakeSent(),
              ElementsAre(cue, Osc("/lighting/layer/2/intensity", int32_t{3})));
  // Nothing more is due, not even a repeat; it looks for changed rates only.
  EXPECT_EQ(streams.Tick(kStart + 2 * interval),
            kStart + 2 * interval + kLookAgain);
  EXPECT_THAT(TakeSent(), ElementsAre(cue));
  streams.Tick(kStart + absl::Seconds(30));
  EXPECT_THAT(TakeSent(), IsEmpty());
}

TEST_F(OscStreamsTest, AValueGoesOutBeforeTheCueThatFollowsIt) {
  OscStreams streams({}, sender_, metrics_);
  ASSERT_TRUE(Apply(streams, Cue(kCue42)).ok());
  ASSERT_TRUE(Apply(streams, Cue(kCue42)).ok());  // waits
  ASSERT_TRUE(Apply(streams, Param(kIntensity2, 1)).ok());
  ASSERT_TRUE(Apply(streams, Param(kIntensity2, 2)).ok());  // waits
  ASSERT_TRUE(Apply(streams, Cue(kCue42, wsc::CueAction::kStop)).ok());
  TakeSent();
  streams.Tick(kStart + absl::Milliseconds(4));
  streams.Tick(kStart + absl::Milliseconds(8));
  EXPECT_THAT(
      TakeSent(),
      ElementsAre(Osc("/lighting/layer/2/intensity", int32_t{2}),
                  Osc("/lighting/cue/42/START"), Osc("/lighting/cue/42/STOP")));
}

// Switched on while nothing is due.
TEST_F(OscStreamsTest, RepeatsAValueWhenAsked) {
  FakeValue<absl::Duration> repeat(absl::ZeroDuration());
  OscStreams streams({.map = {},
                      .rates = {.min_send_interval = absl::Milliseconds(4),
                                .keepalive_interval = repeat}},
                     sender_, metrics_);
  ASSERT_TRUE(Apply(streams, Param(kIntensity2, 1)).ok());
  ASSERT_TRUE(Apply(streams, Cue(kCue42)).ok());
  TakeSent();
  repeat.value = absl::Milliseconds(500);
  streams.Tick(kStart + absl::Seconds(1));
  EXPECT_THAT(TakeSent(),
              ElementsAre(Osc("/lighting/layer/2/intensity", int32_t{1})));
}

TEST_F(OscStreamsTest, FollowsARateThatChanges) {
  FakeValue<absl::Duration> interval(absl::Seconds(1));
  OscStreams streams({.map = {},
                      .rates = {.min_send_interval = interval,
                                .keepalive_interval = absl::ZeroDuration()}},
                     sender_, metrics_);
  ASSERT_TRUE(Apply(streams, Param(kIntensity2, 1)).ok());
  ASSERT_TRUE(Apply(streams, Param(kIntensity2, 2)).ok());
  EXPECT_EQ(streams.Tick(kStart), kStart + absl::Seconds(1));
  TakeSent();
  interval.value = absl::Milliseconds(100);
  streams.Tick(kStart + absl::Milliseconds(100));
  EXPECT_THAT(TakeSent(),
              ElementsAre(Osc("/lighting/layer/2/intensity", int32_t{2})));
}

TEST_F(OscStreamsTest, SendsWaitingParametersBeforeACueToTheSameDevice) {
  OscStreams streams({}, sender_, metrics_);
  ASSERT_TRUE(Apply(streams, Param(kIntensity2, 1)).ok());
  ASSERT_TRUE(Apply(streams, Param(kIntensity2, 2)).ok());  // waits
  TakeSent();
  ASSERT_TRUE(Apply(streams, Cue(kCue42)).ok());
  EXPECT_THAT(TakeSent(),
              ElementsAre(Osc("/lighting/layer/2/intensity", int32_t{2}),
                          Osc("/lighting/cue/42/START")));
}

TEST_F(OscStreamsTest, RefusesMachineParametersWithoutALossAction) {
  OscStreams streams({.map = {Mapping("env.zone.INDEX.density", false, "/f")}},
                     sender_, metrics_);
  EXPECT_EQ(wsc::GetErrorCode(Apply(streams, Param(kFog, 9))),
            wsc::ErrorCode::kConfigError);
  EXPECT_THAT(TakeSent(), IsEmpty());
}

TEST_F(OscStreamsTest, OneSourceControlsAnExclusiveParameterUntilItIsLost) {
  OscMapping fog = Mapping("env.zone.INDEX.density", false, "/fog/{index}");
  fog.on_loss = OscLoss{.safe_value = osc::Argument(int32_t{0})};
  OscStreams streams({.map = {fog}}, sender_, metrics_);
  ASSERT_TRUE(Apply(streams, Param(kFog, 9)).ok());
  EXPECT_EQ(wsc::GetErrorCode(Apply(streams, Param(kFog, 5), kStart, kOther)),
            wsc::ErrorCode::kConfigError);
  EXPECT_THAT(TakeSent(), ElementsAre(Osc("/fog/1", int32_t{9})));

  streams.Remove(kOther);  // not the owner
  const absl::Time later = kStart + absl::Seconds(1);
  streams.Tick(later);
  EXPECT_THAT(TakeSent(), IsEmpty());
  streams.Remove(kConsole);
  streams.Tick(later);
  EXPECT_THAT(TakeSent(), ElementsAre(Osc("/fog/1", int32_t{0})));
  EXPECT_TRUE(
      Apply(streams, Param(kFog, 5), later + absl::Seconds(1), kOther).ok());
  EXPECT_THAT(TakeSent(), ElementsAre(Osc("/fog/1", int32_t{5})));
}

TEST_F(OscStreamsTest, HoldSendsNothingWhenTheSourceIsLost) {
  OscMapping fog = Mapping("env.zone.INDEX.density", false, "/fog");
  fog.on_loss = OscLoss{};
  OscStreams streams({.map = {fog}}, sender_, metrics_);
  ASSERT_TRUE(Apply(streams, Param(kFog, 9)).ok());
  TakeSent();
  streams.Remove(kConsole);
  streams.Tick(kStart + absl::Hours(1));
  EXPECT_THAT(TakeSent(), IsEmpty());
}

TEST_F(OscStreamsTest, SendsToPort8000WithoutAPort) {
  OscStreams streams({}, sender_, metrics_);
  ASSERT_TRUE(Apply(streams, Cue(kCue42, wsc::CueAction::kStart,
                                 {.address = {10, 0, 0, 5}, .port = 0}))
                  .ok());
  ASSERT_EQ(sender_.sent.size(), 1u);
  EXPECT_EQ(sender_.sent[0].to, kDevice);
}

TEST_F(OscStreamsTest, RejectsWhatOscCannotCarry) {
  OscStreams streams({}, sender_, metrics_);
  const auto code = [&](const std::unique_ptr<Built>& built) {
    return wsc::GetErrorCode(Apply(streams, built));
  };
  constexpr auto kRejected = wsc::ErrorCode::kValidationFailed;
  auto channels = Build({}, kDevice);
  channels->packet.body =
      wsc::StreamChannels{.universe = 1, .start_channel = 1, .values = {}};
  EXPECT_EQ(code(channels), kRejected);
  auto hostname = Cue(kCue42);
  if (auto& transport = hostname->packet.transport) {
    transport->addr_type = wsc::AddrType::kHostname;
  }
  EXPECT_EQ(code(hostname), kRejected);
  EXPECT_EQ(code(Cue({Segment::Token(0x01), Segment::Custom("house lights")})),
            kRejected);
  EXPECT_EQ(code(Cue(kCue42, static_cast<wsc::CueAction>(0x66))), kRejected);
  EXPECT_THAT(TakeSent(), IsEmpty());
}

TEST_F(OscStreamsTest, RefusesOneParameterOverTheLimit) {
  OscStreams streams({.map = {}, .max_streams = 2}, sender_, metrics_);
  const auto at = [](uint16_t index) {
    return Param({Segment::Token(0x01), Segment::Token(0x10),
                  Segment::Index(index), Segment::Token(0x40)},
                 1);
  };
  EXPECT_TRUE(Apply(streams, at(1)).ok());
  EXPECT_TRUE(Apply(streams, at(2)).ok());
  EXPECT_EQ(wsc::GetErrorCode(Apply(streams, at(3))),
            wsc::ErrorCode::kConfigError);
  EXPECT_TRUE(Apply(streams, at(1)).ok());  // one it has already
  // Unused for over a minute: forgotten, so there is room again.
  streams.Tick(kStart + absl::Minutes(2));
  EXPECT_TRUE(Apply(streams, at(3), kStart + absl::Minutes(2)).ok());
}

TEST(OscAdapterTest, SendsAndReportsOnItsStrand) {
  asio::io_context io;
  FakeClock clock;
  FakeDatagramSender sender;
  Metrics metrics;
  OscAdapter adapter(io.get_executor(), clock, {}, sender, metrics);
  EXPECT_THAT(adapter.protocols(), ElementsAre(wsc::Protocol::kOsc));

  const auto sink = std::make_shared<FakeReplySink>();
  const auto cue = Cue(kCue42);
  Message message;
  message.frame = std::make_shared<Frame>(1);
  message.packet = cue->packet;
  message.reply = sink;
  adapter.Submit(message);
  EXPECT_THAT(sender.sent, IsEmpty());  // posted, not run inline
  io.poll();
  ASSERT_EQ(sender.sent.size(), 1u);
  EXPECT_EQ(sender.sent[0].bytes, Osc("/lighting/cue/42/START"));
  ASSERT_EQ(sink->results.size(), 1u);
  EXPECT_TRUE(sink->results[0].status.ok());
  EXPECT_EQ(metrics.At({"outputs", "osc", "applied"}).value(), 1u);
  EXPECT_EQ(metrics.At({"outputs", "osc", "cues", "sent"}).value(), 1u);
}

}  // namespace
}  // namespace wsc_server

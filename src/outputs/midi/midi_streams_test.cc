#include "src/outputs/midi/midi_streams.h"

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
#include "src/midi/midi.h"
#include "src/outputs/midi/midi_adapter.h"
#include "src/outputs/midi/midi_map.h"
#include "src/routing/message.h"
#include "src/shaping/policy.h"
#include "src/shaping/source_id.h"
#include "testing/captured_log.h"
#include "testing/fake_midi_sender.h"
#include "testing/fake_value.h"

namespace wsc_server {
namespace {

using midi::Bytes;
using midi::Kind;
using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::SizeIs;
using wsc::Protocol;
using wsc::Segment;
namespace token = wsc::token;

constexpr SourceId kConsole{1};
constexpr SourceId kOther{2};
const absl::Time kStart = absl::UnixEpoch();
constexpr uint8_t kPort = 2;

const std::vector<Segment> kCue42 = {Segment::Token(token::kLighting),
                                     Segment::Token(token::kCue),
                                     Segment::Index(42)};
std::vector<Segment> Level(uint16_t channel) {
  return {Segment::Token(token::kAudio), Segment::Token(0x16),
          Segment::Index(channel), Segment::Token(0x81)};
}
const std::vector<Segment> kFog = {Segment::Token(token::kEnv),
                                   Segment::Token(0x1E), Segment::Index(1),
                                   Segment::Token(0xC0)};

// A packet with the bytes its views point to.
struct Built {
  std::vector<uint8_t> address = std::vector<uint8_t>(600);
  std::vector<uint8_t> value;
  std::array<uint8_t, 1> port{};
  wsc::Packet packet;
};

std::unique_ptr<Built> Build(Protocol protocol,
                             const std::vector<Segment>& segments,
                             uint8_t port) {
  auto built = std::make_unique<Built>();
  const absl::StatusOr<size_t> size =
      wsc::EncodeAddress(segments, built->address);
  EXPECT_TRUE(size.ok()) << size.status();
  built->address.resize(size.value_or(0));
  built->port = {port};
  built->packet.header = {
      .flags = wsc::flags::kTransport | wsc::flags::kGateway, .id = 1};
  built->packet.transport =
      wsc::TransportDescriptor{.protocol = protocol,
                               .iface = wsc::Iface::kUsb,
                               .addr_type = wsc::AddrType::kSerial,
                               .addr_data = built->port,
                               .params = {}};
  return built;
}

std::unique_ptr<Built> Cue(Protocol protocol,
                           const std::vector<Segment>& segments,
                           wsc::CueAction action = wsc::CueAction::kStart,
                           uint8_t port = kPort) {
  auto built = Build(protocol, segments, port);
  built->packet.body =
      wsc::ControlCue{.address = built->address, .action = action};
  return built;
}

std::unique_ptr<Built> Param(const std::vector<Segment>& segments,
                             uint8_t value, uint8_t port = kPort) {
  auto built = Build(Protocol::kMidi, segments, port);
  built->value = {value};
  built->packet.body = wsc::ControlParam{.address = built->address,
                                         .type = wsc::ValueType::kU8,
                                         .value = built->value};
  return built;
}

std::unique_ptr<Built> Time(uint8_t seconds, uint8_t frames, uint8_t rate = 25,
                            Protocol protocol = Protocol::kMtc) {
  auto built = Build(protocol, {}, kPort);
  built->packet.body = wsc::StreamTimecode{.hours = 1,
                                           .minutes = 0,
                                           .seconds = seconds,
                                           .frames = frames,
                                           .rate = rate};
  return built;
}

MidiMapping Mapping(std::string_view address, bool cue, ChannelTarget target) {
  return {.address = AddressPattern::Parse(address).value(),
          .port = std::nullopt,
          .cue = cue,
          .action = std::nullopt,
          .target = target,
          .on_loss = std::nullopt};
}

// audio.channel.INDEX.level -> controller 7 on that channel.
MidiMapping Volume() {
  return Mapping(
      "audio.channel.INDEX.level", false,
      {.kind = Kind::kControlChange, .channel = std::nullopt, .number = 7});
}

const RateLimits kNoLimit = {.min_send_interval = absl::ZeroDuration(),
                             .keepalive_interval = absl::ZeroDuration()};

class MidiStreamsTest : public testing::Test {
 protected:
  // Applies the packet and sends what is due at `now`.
  absl::Status Apply(MidiStreams& streams, const std::unique_ptr<Built>& built,
                     absl::Time now = kStart, SourceId source = kConsole) {
    const absl::Status status = streams.Apply(source, built->packet);
    streams.Tick(now);
    return status;
  }
  static std::optional<wsc::ErrorCode> Code(const absl::Status& status) {
    return wsc::GetErrorCode(status);
  }
  // Gives the cues that wait their time.
  static void Settle(MidiStreams& streams) {
    for (int ms = 1; ms <= 100; ++ms) {
      streams.Tick(kStart + absl::Milliseconds(ms));
    }
  }
  // What was sent, all of it to kPort.
  std::vector<Bytes> TakeSent() {
    std::vector<Bytes> messages;
    for (auto& [port, message] : sender_.sent) {
      EXPECT_EQ(port, kPort);
      messages.push_back(std::move(message));
    }
    sender_.sent.clear();
    return messages;
  }

  FakeMidiSender sender_;
  Metrics metrics_;
};

TEST_F(MidiStreamsTest, SendsMscCuesWithoutAnEntry) {
  MidiStreams streams({}, sender_, metrics_);
  const auto msc = [](midi::MscCommand command) {
    return midi::ShowControl(0x7F, midi::MscFormat::kLighting, command, "42",
                             "");
  };
  using enum wsc::CueAction;
  for (const auto action : {kLoad, kStart, kPause, kResume, kStop, kRelease}) {
    ASSERT_TRUE(Apply(streams, Cue(Protocol::kMsc, kCue42, action)).ok());
  }
  Settle(streams);
  EXPECT_THAT(
      TakeSent(),
      ElementsAre(msc(midi::MscCommand::kLoad), msc(midi::MscCommand::kGo),
                  msc(midi::MscCommand::kStop), msc(midi::MscCommand::kResume),
                  msc(midi::MscCommand::kStop), msc(midi::MscCommand::kGoOff)));
  // No cue number, or no MSC: nothing to guess.
  EXPECT_EQ(Code(Apply(streams, Cue(Protocol::kMsc, Level(3)))),
            wsc::ErrorCode::kNoRoute);
  EXPECT_EQ(Code(Apply(streams, Cue(Protocol::kMidi, kCue42))),
            wsc::ErrorCode::kNoRoute);
  EXPECT_EQ(Code(Apply(streams, Param(Level(3), 1))), wsc::ErrorCode::kNoRoute);
}

// F-17
TEST_F(MidiStreamsTest, IgnoresMulticastWithAWarning) {
  MidiStreams streams({}, sender_, metrics_);
  const CapturedLog log;
  for (int i = 0; i < 2; ++i) {
    const auto cue = Cue(Protocol::kMsc, kCue42);
    cue->packet.header.flags |= wsc::flags::kMulticast;
    ASSERT_TRUE(Apply(streams, cue).ok());
  }
  Settle(streams);
  EXPECT_THAT(TakeSent(), SizeIs(2));
  // Once: a console may set the flag on every packet.
  EXPECT_THAT(log.messages(),
              ElementsAre("MIDI has no multicast, sent to port 2 only"));
}

TEST_F(MidiStreamsTest, UsesTheFirstEntryThatMatches) {
  MidiMapping msc = Mapping("lighting.cue.INDEX", true, ChannelTarget{});
  msc.target = MscTarget{.device_id = 5,
                         .format = midi::MscFormat::kLighting,
                         .list = "1",
                         .cue = "{index}"};
  const ChannelTarget note = {
      .kind = Kind::kNote, .channel = 1, .number = std::nullopt, .value = 127};
  MidiMapping elsewhere = Mapping("lighting.cue.INDEX", true, note);
  elsewhere.port = 9;
  MidiMapping start = Mapping("lighting.cue.INDEX", true, note);
  start.action = wsc::CueAction::kStart;
  MidiMapping stop = start;
  stop.action = wsc::CueAction::kStop;
  std::get<ChannelTarget>(stop.target).value = 0;
  MidiStreams streams({.map = {msc, elsewhere, start, stop}}, sender_,
                      metrics_);
  ASSERT_TRUE(Apply(streams, Cue(Protocol::kMsc, kCue42)).ok());
  ASSERT_TRUE(Apply(streams, Cue(Protocol::kMidi, kCue42)).ok());
  ASSERT_TRUE(
      Apply(streams, Cue(Protocol::kMidi, kCue42, wsc::CueAction::kStop)).ok());
  EXPECT_EQ(Code(Apply(streams,
                       Cue(Protocol::kMidi, kCue42, wsc::CueAction::kPause))),
            wsc::ErrorCode::kNoRoute);
  Settle(streams);
  EXPECT_THAT(TakeSent(),
              ElementsAre(midi::ShowControl(5, midi::MscFormat::kLighting,
                                            midi::MscCommand::kGo, "42", "1"),
                          Bytes({0x90, 42, 127}), Bytes({0x90, 42, 0})));
}

TEST_F(MidiStreamsTest, SendsParametersByTheirValue) {
  MidiStreams streams(
      {.map = {Volume(),
               Mapping(
                   "audio.scene.INDEX.value", false,
                   {.kind = Kind::kProgramChange, .channel = 4, .number = 0})}},
      sender_, metrics_);
  ASSERT_TRUE(Apply(streams, Param(Level(3), 100)).ok());
  ASSERT_TRUE(
      Apply(streams, Param({Segment::Token(token::kAudio), Segment::Token(0x1A),
                            Segment::Index(1), Segment::Token(0xD4)},
                           9))
          .ok());
  EXPECT_THAT(TakeSent(), ElementsAre(Bytes({0xB2, 7, 100}), Bytes({0xC3, 9})));
  EXPECT_EQ(Code(Apply(streams, Param(Level(17), 1))),
            wsc::ErrorCode::kValidationFailed);
}

TEST_F(MidiStreamsTest, FollowsARateThatChanges) {
  FakeValue<absl::Duration> interval(absl::Seconds(1));
  MidiStreams streams({.map = {Volume()},
                       .rates = {.min_send_interval = interval,
                                 .keepalive_interval = absl::ZeroDuration()}},
                      sender_, metrics_);
  ASSERT_TRUE(Apply(streams, Param(Level(1), 1)).ok());
  ASSERT_TRUE(Apply(streams, Param(Level(1), 2)).ok());
  EXPECT_EQ(streams.Tick(kStart), kStart + absl::Seconds(1));
  TakeSent();
  interval.value = absl::Milliseconds(100);
  streams.Tick(kStart + absl::Milliseconds(100));
  EXPECT_THAT(TakeSent(), ElementsAre(Bytes({0xB0, 7, 2})));
}

// Three bytes take about 1 ms on the wire; 5 ms of them may wait there.
TEST_F(MidiStreamsTest, DelaysCuesByTheRateAndByTheLine) {
  const MidiMapping note =
      Mapping("lighting.cue.INDEX", true,
              {.kind = Kind::kNote, .channel = 1, .number = 60, .value = 127});
  const auto send_ten = [&](const RateLimits& rates) {
    MidiStreams streams({.map = {note}, .rates = rates}, sender_, metrics_);
    for (int i = 0; i < 10; ++i) {
      EXPECT_TRUE(Apply(streams, Cue(Protocol::kMidi, kCue42)).ok());
    }
    const size_t at_once = TakeSent().size();
    Settle(streams);
    EXPECT_THAT(TakeSent(), SizeIs(10 - at_once));  // none is lost
    return at_once;
  };
  EXPECT_EQ(send_ten(EventRates()), 1u);
  EXPECT_EQ(send_ten(kNoLimit), 6u);  // the line is the limit
}

TEST_F(MidiStreamsTest, SendsWaitingParametersBeforeACueToTheSamePort) {
  MidiStreams streams({.map = {Volume()}}, sender_, metrics_);
  for (const uint8_t value : std::to_array<uint8_t>({1, 2, 3})) {
    ASSERT_TRUE(Apply(streams, Param(Level(1), value)).ok());
  }
  EXPECT_THAT(TakeSent(), ElementsAre(Bytes({0xB0, 7, 1})));
  ASSERT_TRUE(Apply(streams, Cue(Protocol::kMsc, kCue42)).ok());
  EXPECT_THAT(TakeSent(), ElementsAre(Bytes({0xB0, 7, 3}), SizeIs(9)));
}

// 16 parameters at 250 Hz are 12000 bytes/s: more than MIDI's 3125.
TEST_F(MidiStreamsTest, KeepsToTheSpeedOfTheWireAndStarvesNoParameter) {
  MidiStreams streams({.map = {Volume()}}, sender_, metrics_);
  std::array<int, 16> sent{};
  size_t bytes = 0;
  for (int ms = 0; ms < 1000; ++ms) {
    const absl::Time now = kStart + absl::Milliseconds(ms);
    for (uint16_t channel = 1; channel <= 16; ++channel) {
      ASSERT_TRUE(
          streams
              .Apply(
                  kConsole,
                  Param(Level(channel), static_cast<uint8_t>(ms % 128))->packet)
              .ok());
    }
    streams.Tick(now);
    for (const Bytes& message : TakeSent()) {
      bytes += message.size();
      ++sent[message[0] & 0x0F];
    }
  }
  EXPECT_LE(bytes, 3125u + 20u);
  EXPECT_GE(bytes, 3000u);
  EXPECT_THAT(sent,
              testing::Each(testing::AllOf(testing::Ge(55), testing::Le(75))));
}

TEST_F(MidiStreamsTest, OneSourceControlsAnExclusiveParameterUntilItIsLost) {
  MidiMapping fog = Mapping(
      "env.zone.INDEX.density", false,
      {.kind = Kind::kControlChange, .channel = 1, .number = std::nullopt});
  MidiStreams without({.map = {fog}}, sender_, metrics_);
  EXPECT_EQ(Code(Apply(without, Param(kFog, 9))), wsc::ErrorCode::kConfigError);

  fog.on_loss = MidiLoss{.safe_value = uint8_t{0}};
  MidiStreams streams({.map = {fog}}, sender_, metrics_);
  ASSERT_TRUE(Apply(streams, Param(kFog, 9)).ok());
  EXPECT_EQ(Code(Apply(streams, Param(kFog, 5), kStart, kOther)),
            wsc::ErrorCode::kConfigError);
  streams.Remove(kConsole);
  streams.Tick(kStart + absl::Seconds(1));
  EXPECT_THAT(TakeSent(),
              ElementsAre(Bytes({0xB0, 1, 9}), Bytes({0xB0, 1, 0})));
}

TEST_F(MidiStreamsTest, SpreadsTimecodeOverQuarterFrames) {
  MidiStreams streams({}, sender_, metrics_);
  const midi::Timecode first = {.hours = 1,
                                .minutes = 0,
                                .seconds = 2,
                                .frames = 3,
                                .rate = midi::MtcRate::k25};
  const auto piece = [&first](int i) { return midi::QuarterFrame(first, i); };
  ASSERT_TRUE(Apply(streams, Time(2, 3)).ok());
  EXPECT_THAT(TakeSent(), ElementsAre(midi::FullFrame(first), piece(0)));
  EXPECT_EQ(streams.Tick(kStart), kStart + absl::Milliseconds(10));
  streams.Tick(kStart + absl::Milliseconds(20));
  EXPECT_THAT(TakeSent(), ElementsAre(piece(1), piece(2)));
  // The next frame comes early: what still waits goes out before it.
  ASSERT_TRUE(Apply(streams, Time(2, 4), kStart + absl::Milliseconds(29)).ok());
  EXPECT_THAT(TakeSent(), ElementsAre(piece(3), piece(4)));
  streams.Tick(kStart + absl::Milliseconds(60));
  EXPECT_THAT(TakeSent(), ElementsAre(piece(5), piece(6), piece(7)));
  // No more timecode, no more MTC (spec 04: receivers do not extrapolate).
  EXPECT_EQ(streams.Tick(kStart + absl::Seconds(1)), absl::InfiniteFuture());
  EXPECT_THAT(TakeSent(), IsEmpty());
}

TEST_F(MidiStreamsTest, LocatesAfterAJumpButNotAfterALostFrame) {
  MidiStreams streams({}, sender_, metrics_);
  const auto sizes = [this] {
    std::vector<size_t> all;
    for (const Bytes& message : TakeSent()) all.push_back(message.size());
    return all;
  };
  ASSERT_TRUE(Apply(streams, Time(2, 2, 30)).ok());
  EXPECT_THAT(sizes(), ElementsAre(10, 2));
  // The same frame again, e.g. paused: the rest of it only.
  ASSERT_TRUE(
      Apply(streams, Time(2, 2, 30), kStart + absl::Milliseconds(40)).ok());
  EXPECT_THAT(sizes(), ElementsAre(2, 2, 2));
  // Frames 3 and 4 are lost. MTC starts again at an even frame.
  ASSERT_TRUE(
      Apply(streams, Time(2, 5, 30), kStart + absl::Milliseconds(99)).ok());
  EXPECT_THAT(sizes(), IsEmpty());
  ASSERT_TRUE(
      Apply(streams, Time(2, 6, 30), kStart + absl::Milliseconds(132)).ok());
  EXPECT_THAT(TakeSent(), ElementsAre(Bytes({0xF1, 0x06})));
  // Back to the start of the song.
  ASSERT_TRUE(Apply(streams, Time(0, 0, 30), kStart + absl::Seconds(1)).ok());
  EXPECT_THAT(sizes(), ElementsAre(2, 2, 2, 10, 2));
}

TEST_F(MidiStreamsTest, OneSourceSendsTimecodeToAPort) {
  MidiStreams streams({}, sender_, metrics_);
  ASSERT_TRUE(Apply(streams, Time(1, 0, 25, Protocol::kMidi)).ok());
  EXPECT_EQ(Code(Apply(streams, Time(9, 0), kStart, kOther)),
            wsc::ErrorCode::kConfigError);
  streams.Remove(kConsole);
  TakeSent();
  streams.Tick(kStart + absl::Seconds(1));
  EXPECT_THAT(TakeSent(), IsEmpty());
  EXPECT_TRUE(Apply(streams, Time(9, 0), kStart, kOther).ok());
}

TEST_F(MidiStreamsTest, ReachesItsPortsPluggedOrNot) {
  EXPECT_TRUE(
      MidiStreams::Reaches(sender_, Cue(Protocol::kMsc, kCue42)->packet));
  sender_.unplugged = true;
  EXPECT_TRUE(
      MidiStreams::Reaches(sender_, Cue(Protocol::kMsc, kCue42)->packet));
  EXPECT_FALSE(MidiStreams::Reaches(
      sender_,
      Cue(Protocol::kMsc, kCue42, wsc::CueAction::kStart, 10)->packet));
}

TEST_F(MidiStreamsTest, RejectsWhatMidiCannotCarry) {
  MidiStreams streams({.map = {Volume()}}, sender_, metrics_);
  constexpr auto kRejected = wsc::ErrorCode::kValidationFailed;
  auto channels = Build(Protocol::kMidi, {}, kPort);
  channels->packet.body =
      wsc::StreamChannels{.universe = 1, .start_channel = 1, .values = {}};
  EXPECT_EQ(Code(Apply(streams, channels)), kRejected);
  auto no_port = Param(Level(1), 1);
  if (auto& transport = no_port->packet.transport) {
    transport->addr_type = wsc::AddrType::kNone;
    transport->addr_data = {};
  }
  EXPECT_EQ(Code(Apply(streams, no_port)), kRejected);
  EXPECT_EQ(Code(Apply(streams, Cue(Protocol::kMtc, kCue42))), kRejected);
  EXPECT_EQ(Code(Apply(streams, Time(0, 0, 25, Protocol::kMsc))), kRejected);
  EXPECT_EQ(Code(Apply(streams, Time(0, 0, 23))), kRejected);
  EXPECT_EQ(Code(Apply(streams, Cue(Protocol::kMsc, kCue42,
                                    static_cast<wsc::CueAction>(0x66)))),
            kRejected);
  EXPECT_EQ(Code(Apply(streams, Param(Level(1), 1, 77))),
            wsc::ErrorCode::kNoRoute);  // no such port
  EXPECT_THAT(TakeSent(), IsEmpty());
}

TEST(MidiAdapterTest, SendsAndReportsOnItsStrand) {
  asio::io_context io;
  FakeClock clock;
  FakeMidiSender sender;
  Metrics metrics;
  MidiAdapter adapter(io.get_executor(), clock, {}, sender, metrics);
  EXPECT_THAT(adapter.protocols(),
              ElementsAre(Protocol::kMidi, Protocol::kMsc, Protocol::kMtc));
  const auto sink = std::make_shared<FakeReplySink>();
  const auto cue = Cue(Protocol::kMsc, kCue42);
  Message message;
  message.frame = std::make_shared<Frame>(1);
  message.packet = cue->packet;
  message.reply = sink;
  adapter.Submit(message);
  io.poll();
  EXPECT_THAT(sender.sent, SizeIs(1));
  ASSERT_THAT(sink->results, SizeIs(1));
  EXPECT_TRUE(sink->results[0].status.ok());
  EXPECT_EQ(metrics.At({"outputs", "midi", "cues", "sent"}).value(), 1u);
}

}  // namespace
}  // namespace wsc_server

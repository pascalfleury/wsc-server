#include "src/outputs/dmx512/dmx512_adapter.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "absl/strings/str_cat.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/testing/fake_clock.h"
#include "libwsc_server/testing/fake_reply_sink.h"
#include "src/metrics/metrics.h"
#include "src/routing/message.h"
#include "src/shaping/policy.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_stream.h"
#include "testing/captured_log.h"
#include "testing/fake_dmx_ports.h"
#include "testing/fake_value.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::HasSubstr;
using usb_dmx::FakeDmxPort;
using usb_dmx::FakeDmxPortDirectory;

constexpr std::array<uint8_t, 4> kEnttecPro = {0x04, 0x03, 0x60, 0x01};
constexpr std::array<uint8_t, 1> kSerial1 = {1};

Message Channels(uint16_t universe, std::span<const uint8_t> values,
                 wsc::AddrType addr_type, std::span<const uint8_t> addr,
                 SourceId source = SourceId{1}) {
  Message message;
  message.frame = std::make_shared<Frame>(1);
  message.packet.header.id = 1;
  message.packet.header.flags = wsc::flags::kTransport | wsc::flags::kGateway;
  message.packet.body = wsc::StreamChannels{
      .universe = universe, .start_channel = 1, .values = values};
  message.packet.transport = wsc::TransportDescriptor{
      .protocol = wsc::Protocol::kDmx512,
      .iface = addr_type == wsc::AddrType::kSerial ? wsc::Iface::kSerial
                                                   : wsc::Iface::kUsb,
      .addr_type = addr_type,
      .addr_data = addr,
      .params = {}};
  message.source = source;
  return message;
}

class Dmx512AdapterTest : public testing::Test {
 protected:
  Dmx512AdapterTest() {
    // Port 1: an Enttec Pro on universe 3, port 2: SERIAL index 1, universe 3.
    directory_.entries = {{.usb = {.vendor = 0x0403, .product = 0x6001},
                           .serial = 0,
                           .universe = 3,
                           .port = pro_},
                          {.usb = {.vendor = 0x1FC9, .product = 0x0094},
                           .serial = 1,
                           .universe = 3,
                           .port = max_}};
  }
  std::optional<wsc::ErrorCode> Submit(Message message) {
    message.reply = sink_;
    adapter_.Submit(std::move(message));
    Poll();
    const absl::Status status = sink_->results.back().status;
    return status.ok() ? std::nullopt : wsc::GetErrorCode(status);
  }

  // poll() leaves the context stopped once it runs out of work.
  void Poll() {
    io_.restart();
    io_.poll();
  }

  asio::io_context io_;
  FakeClock clock_;
  FakeDmxPortDirectory directory_;
  std::shared_ptr<FakeDmxPort> pro_ = std::make_shared<FakeDmxPort>(1);
  std::shared_ptr<FakeDmxPort> max_ = std::make_shared<FakeDmxPort>(2);
  std::shared_ptr<FakeReplySink> sink_ = std::make_shared<FakeReplySink>();
  UniverseStreamConfig config_{
      .policy =
          [](uint16_t /*universe*/) {
            return UniversePolicy{
                .rates = {.min_send_interval = absl::ZeroDuration(),
                          .keepalive_interval = absl::ZeroDuration()},
                .partial_dmx = false};
          },
      .merge = {},
      .loss_action = LossAction::kRelease,
      .ranges = {}};
  Metrics metrics_;
  Dmx512Adapter adapter_{io_.get_executor(), clock_, config_, directory_,
                         metrics_};
};

TEST_F(Dmx512AdapterTest, TheAddressNarrowsThePortsOfTheUniverse) {
  const std::vector<uint8_t> values = {7, 8};
  EXPECT_EQ(Submit(Channels(3, values, wsc::AddrType::kUsb, kEnttecPro)),
            std::nullopt);
  ASSERT_EQ(pro_->frames.size(), 1u);
  EXPECT_THAT(std::span(pro_->frames[0]).first(2), ElementsAre(7, 8));
  EXPECT_TRUE(max_->frames.empty());

  EXPECT_EQ(Submit(Channels(3, values, wsc::AddrType::kSerial, kSerial1)),
            std::nullopt);
  EXPECT_EQ(max_->frames.size(), 1u);

  const std::vector<uint8_t> both = {9};
  EXPECT_EQ(Submit(Channels(3, both, wsc::AddrType::kNone, {})), std::nullopt);
  clock_.Advance(absl::Seconds(1));
  Poll();
  EXPECT_EQ(pro_->frames.size(), 2u);
  EXPECT_EQ(max_->frames.size(), 2u);

  EXPECT_EQ(metrics_.At({"outputs", "dmx512", "applied"}).value(), 3u);
  EXPECT_EQ(metrics_
                .At({"outputs", "dmx512", "streams", absl::StrCat(pro_->id()),
                     "3", "sent"})
                .value(),
            2u);
}

// F-17
TEST_F(Dmx512AdapterTest, IgnoresMulticastWithAWarning) {
  const std::vector<uint8_t> values = {7};
  Message message = Channels(3, values, wsc::AddrType::kUsb, kEnttecPro);
  message.packet.header.flags |= wsc::flags::kMulticast;
  const CapturedLog log;
  EXPECT_EQ(Submit(std::move(message)), std::nullopt);
  EXPECT_EQ(pro_->frames.size(), 1u);
  EXPECT_TRUE(max_->frames.empty());
  EXPECT_THAT(log.messages(),
              ElementsAre(HasSubstr("DMX512 has no multicast")));
}

TEST_F(Dmx512AdapterTest, KeepsTheRatesOfDmxByDefault) {
  Dmx512Adapter adapter(io_.get_executor(), clock_, UniverseStreamConfig(),
                        directory_, metrics_);
  const std::vector<uint8_t> first = {1};
  const std::vector<uint8_t> second = {2};
  for (const std::vector<uint8_t>& values : {first, second}) {
    Message message = Channels(3, values, wsc::AddrType::kNone, {});
    message.reply = sink_;
    adapter.Submit(std::move(message));
    Poll();
  }
  EXPECT_EQ(pro_->frames.size(), 1u);  // the second is too early
  const auto run_until_sent = [this](size_t frames) {  // the adapter's timer
    io_.restart();
    const absl::Time end = absl::Now() + absl::Seconds(5);
    while (pro_->frames.size() < frames && absl::Now() < end) {
      io_.run_one_for(std::chrono::milliseconds(100));
    }
    return pro_->frames.size();
  };
  clock_.Advance(absl::Seconds(1) / 44);
  ASSERT_EQ(run_until_sent(2), 2u);
  EXPECT_EQ(pro_->frames[1][0], 2);
  clock_.Advance(absl::Seconds(1));
  EXPECT_EQ(run_until_sent(3), 3u);  // repeated
}

TEST_F(Dmx512AdapterTest, FollowsARateThatChanges) {
  FakeValue<absl::Duration> shortest(absl::Seconds(1));
  config_.policy = [&](uint16_t /*universe*/) {
    return UniversePolicy{.rates = {.min_send_interval = shortest,
                                    .keepalive_interval = absl::ZeroDuration()},
                          .partial_dmx = true};
  };
  Dmx512Adapter adapter(io_.get_executor(), clock_, config_, directory_,
                        metrics_);
  const std::vector<uint8_t> values = {1};
  const auto submit = [&] {
    Message message = Channels(3, values, wsc::AddrType::kNone, {});
    message.reply = sink_;
    adapter.Submit(std::move(message));
    Poll();
    return pro_->frames.size();
  };
  EXPECT_EQ(submit(), 1u);
  EXPECT_THAT(pro_->frames[0], ElementsAre(1));  // partial_dmx
  clock_.Advance(absl::Milliseconds(100));
  EXPECT_EQ(submit(), 1u);  // waits
  shortest.value = absl::Milliseconds(100);
  EXPECT_EQ(submit(), 2u);
}

TEST_F(Dmx512AdapterTest, NoPortOrAnUnpluggedPortIsNoRoute) {
  const std::vector<uint8_t> values = {7};
  EXPECT_EQ(Submit(Channels(4, values, wsc::AddrType::kNone, {})),
            wsc::ErrorCode::kNoRoute);
  pro_->online_ = false;
  EXPECT_EQ(Submit(Channels(3, values, wsc::AddrType::kUsb, kEnttecPro)),
            wsc::ErrorCode::kNoRoute);
}

TEST_F(Dmx512AdapterTest, PlacesHereTheUniversesOfItsPortsPluggedOrNot) {
  const std::vector<uint8_t> values = {7};
  EXPECT_EQ(
      adapter_.Place(Channels(4, values, wsc::AddrType::kNone, {}).packet),
      Placement::kBetterElsewhere);
  constexpr std::array<uint8_t, 4> kOther = {0x16, 0xC0, 0x05, 0xDC};
  EXPECT_EQ(
      adapter_.Place(Channels(3, values, wsc::AddrType::kUsb, kOther).packet),
      Placement::kBetterElsewhere);
  pro_->online_ = false;
  EXPECT_EQ(adapter_.Place(
                Channels(3, values, wsc::AddrType::kUsb, kEnttecPro).packet),
            Placement::kHere);
}

TEST_F(Dmx512AdapterTest, ABadAddressFailsValidation) {
  constexpr std::array<uint8_t, 6> kIpv4 = {10, 0, 0, 1, 0, 1};
  const std::vector<uint8_t> values = {7};
  EXPECT_EQ(Submit(Channels(3, values, wsc::AddrType::kIpv4, kIpv4)),
            wsc::ErrorCode::kValidationFailed);
}

TEST_F(Dmx512AdapterTest, TheLastSourceLeavingReleasesThePort) {
  const std::vector<uint8_t> values = {7};
  ASSERT_EQ(Submit(Channels(3, values, wsc::AddrType::kUsb, kEnttecPro)),
            std::nullopt);
  adapter_.RemoveSource(SourceId{2});  // not a source
  Poll();
  EXPECT_EQ(pro_->releases, 0);
  adapter_.RemoveSource(SourceId{1});
  Poll();
  EXPECT_EQ(pro_->releases, 1);
}

}  // namespace
}  // namespace wsc_server

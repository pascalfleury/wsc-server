#include "src/routing/router.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/testing/fake_reply_sink.h"
#include "src/routing/message.h"
#include "src/routing/output_adapter.h"
#include "testing/fake_output_adapter.h"

namespace wsc_server {
namespace {

using ::testing::Optional;

using FakeAdapter = FakeOutputAdapter;

constexpr std::array<uint8_t, 6> kIpv4 = {239, 255, 0, 1, 0x15, 0xC0};

Message Forward(wsc::Protocol protocol, wsc::Iface iface) {
  Message message;
  message.frame = std::make_shared<Frame>(16);
  message.packet.header.flags = wsc::flags::kTransport | wsc::flags::kGateway;
  message.packet.header.id = 1;
  message.packet.body = wsc::StreamChannels{};
  message.packet.transport =
      wsc::TransportDescriptor{.protocol = protocol,
                               .iface = iface,
                               .addr_type = wsc::AddrType::kIpv4,
                               .addr_data = kIpv4,
                               .params = {}};
  return message;
}

std::optional<wsc::ErrorCode> RouteError(const Router& router, Message m) {
  return wsc::GetErrorCode(router.Route(std::move(m)));
}

TEST(RouterTest, SubmitsToTheAdapterOfTheProtocol) {
  FakeAdapter sacn(wsc::Protocol::kSacn, {wsc::Iface::kUdp});
  FakeAdapter artnet(wsc::Protocol::kArtNet, {wsc::Iface::kUdp});
  Router router;
  ASSERT_TRUE(router.Register(sacn).ok());
  ASSERT_TRUE(router.Register(artnet).ok());

  const Message message = Forward(wsc::Protocol::kSacn, wsc::Iface::kUdp);
  ASSERT_TRUE(router.Route(message).ok());
  ASSERT_EQ(sacn.submitted.size(), 1u);
  EXPECT_EQ(sacn.submitted[0].frame, message.frame);  // shared, not copied
  EXPECT_TRUE(artnet.submitted.empty());
}

TEST(RouterTest, RoutesByProtocolAndInterface) {
  // DMX512 over USB and over serial are different drivers.
  FakeAdapter usb(wsc::Protocol::kDmx512, {wsc::Iface::kUsb});
  FakeAdapter serial(wsc::Protocol::kDmx512, {wsc::Iface::kSerial});
  Router router;
  ASSERT_TRUE(router.Register(usb).ok());
  ASSERT_TRUE(router.Register(serial).ok());
  Message message = Forward(wsc::Protocol::kDmx512, wsc::Iface::kSerial);
  std::optional<wsc::TransportDescriptor>& td = message.packet.transport;
  if (!td) FAIL() << "no transport descriptor";
  td->addr_type = wsc::AddrType::kSerial;
  td->addr_data = std::span(kIpv4).first(1);
  ASSERT_TRUE(router.Route(message).ok());
  EXPECT_EQ(serial.submitted.size(), 1u);
  EXPECT_TRUE(usb.submitted.empty());
}

TEST(RouterTest, OneAdapterCanServeSeveralInterfaces) {
  FakeAdapter osc(wsc::Protocol::kOsc, {wsc::Iface::kUdp, wsc::Iface::kTcp});
  Router router;
  ASSERT_TRUE(router.Register(osc).ok());
  Message message = Forward(wsc::Protocol::kOsc, wsc::Iface::kTcp);
  message.packet.body = wsc::ControlCue{};
  static constexpr std::array<uint8_t, 2> kAddress = {0x01, 0x00};
  std::get<wsc::ControlCue>(message.packet.body).address = kAddress;
  ASSERT_TRUE(router.Route(message).ok());
  EXPECT_EQ(osc.submitted.size(), 1u);
}

TEST(RouterTest, RefusesASecondAdapterForAProtocolAndInterface) {
  FakeAdapter a(wsc::Protocol::kOsc, {wsc::Iface::kUdp});
  FakeAdapter b(wsc::Protocol::kOsc, {wsc::Iface::kTcp, wsc::Iface::kUdp});
  Router router;
  ASSERT_TRUE(router.Register(a).ok());
  EXPECT_EQ(router.Register(b).code(), absl::StatusCode::kAlreadyExists);
  // Nothing of b was registered: OSC over TCP still has no adapter.
  EXPECT_THAT(
      RouteError(router, Forward(wsc::Protocol::kOsc, wsc::Iface::kTcp)),
      Optional(wsc::ErrorCode::kNoRoute));
}

TEST(RouterTest, AnswersNoRouteWithoutAdapterOrGateway) {
  FakeAdapter sacn(wsc::Protocol::kSacn, {wsc::Iface::kUdp});
  Router router;
  ASSERT_TRUE(router.Register(sacn).ok());
  EXPECT_THAT(
      RouteError(router, Forward(wsc::Protocol::kArtNet, wsc::Iface::kUdp)),
      Optional(wsc::ErrorCode::kNoRoute));

  Message internal = Forward(wsc::Protocol::kSacn, wsc::Iface::kUdp);
  internal.packet.header.flags = wsc::flags::kTransport;  // GW = 0
  EXPECT_THAT(RouteError(router, internal), Optional(wsc::ErrorCode::kNoRoute));
  EXPECT_TRUE(sacn.submitted.empty());
}

TEST(RouterTest, AnswersConfigErrorForADisabledAdapter) {
  FakeAdapter sacn(wsc::Protocol::kSacn, {wsc::Iface::kUdp});
  sacn.enabled_ = false;
  Router router;
  ASSERT_TRUE(router.Register(sacn).ok());
  EXPECT_THAT(
      RouteError(router, Forward(wsc::Protocol::kSacn, wsc::Iface::kUdp)),
      Optional(wsc::ErrorCode::kConfigError));
  EXPECT_TRUE(sacn.submitted.empty());
}

TEST(RouterTest, AnswersQueriesForAdaptersThatTakeNone) {
  FakeAdapter sacn(wsc::Protocol::kSacn, {wsc::Iface::kUdp});
  Router router;
  ASSERT_TRUE(router.Register(sacn).ok());
  const auto sink = std::make_shared<FakeReplySink>();
  Message message = Forward(wsc::Protocol::kSacn, wsc::Iface::kUdp);
  message.packet.body = wsc::StateQuery{
      .type = wsc::QueryType::kDiscover, .target_id = "", .extra = {}};
  message.reply = sink;
  ASSERT_TRUE(router.Route(message).ok());
  EXPECT_TRUE(sacn.submitted.empty());
  ASSERT_EQ(sink->answers.size(), 1u);
  EXPECT_EQ(sink->answers[0].answer.status, wsc::AnswerStatus::kNotSupported);

  sacn.takes_queries = true;
  ASSERT_TRUE(router.Route(message).ok());
  EXPECT_EQ(sacn.submitted.size(), 1u);
}

TEST(RouterTest, ValidatesBeforeRouting) {
  FakeAdapter sacn(wsc::Protocol::kSacn, {wsc::Iface::kUdp});
  Router router;
  ASSERT_TRUE(router.Register(sacn).ok());
  EXPECT_THAT(
      RouteError(router, Forward(wsc::Protocol::kSacn, wsc::Iface::kSerial)),
      Optional(wsc::ErrorCode::kIncompatibleIface));
  EXPECT_TRUE(sacn.submitted.empty());
}

TEST(RouterTest, TellsEveryAdapterOnceWhenASourceIsGone) {
  FakeAdapter sacn(wsc::Protocol::kSacn, {wsc::Iface::kUdp});
  FakeAdapter dmx(wsc::Protocol::kDmx512,
                  {wsc::Iface::kUsb, wsc::Iface::kSerial});
  Router router;
  ASSERT_TRUE(router.Register(sacn).ok());
  ASSERT_TRUE(router.Register(dmx).ok());
  const SourceId first = router.AddSource();
  const SourceId second = router.AddSource();
  EXPECT_NE(first, second);
  EXPECT_NE(first, SourceId::kNone);

  router.RemoveSource(second);
  EXPECT_THAT(sacn.removed, ::testing::ElementsAre(second));
  EXPECT_THAT(dmx.removed, ::testing::ElementsAre(second));
}

// A server whose next hop is `next`, on the network 192.168.1.0/24, with an
// Art-Net output.
class NextHopTest : public testing::Test {
 protected:
  NextHopTest() {
    EXPECT_TRUE(router_.Register(artnet_).ok());
    router_.SetNextHop(
        next_, {{.address = {192, 168, 1, 10}, .netmask = {255, 255, 255, 0}}});
  }

  // Art-Net to `address`, unicast.
  static Message ArtNetTo(const std::array<uint8_t, 6>& address) {
    Message message = Forward(wsc::Protocol::kArtNet, wsc::Iface::kUdp);
    if (std::optional<wsc::TransportDescriptor>& td =
            message.packet.transport) {
      td->addr_data = address;
    }
    return message;
  }

  // Where the router sent the message: "here", "next" or its error.
  std::string Destination(Message message) {
    const size_t here = artnet_.submitted.size();
    const size_t next = next_.submitted.size();
    const absl::Status status = router_.Route(std::move(message));
    if (!status.ok()) return std::string(status.message());
    if (artnet_.submitted.size() > here) return "here";
    if (next_.submitted.size() > next) return "next";
    return "nowhere";
  }

  FakeAdapter artnet_{wsc::Protocol::kArtNet, {wsc::Iface::kUdp}};
  FakeAdapter next_{wsc::Protocol::kRaw, {}};
  Router router_;
};

TEST_F(NextHopTest, OutputsWhatItCanSeeOnItsNetworks) {
  EXPECT_EQ(Destination(ArtNetTo(kIpv4)), "here");  // multicast address
  EXPECT_EQ(Destination(ArtNetTo({192, 168, 1, 77, 0x19, 0x36})), "here");
  EXPECT_EQ(Destination(ArtNetTo({192, 168, 1, 255, 0x19, 0x36})), "here");
  EXPECT_EQ(Destination(ArtNetTo({255, 255, 255, 255, 0x19, 0x36})), "here");
  EXPECT_EQ(Destination(ArtNetTo({127, 0, 0, 1, 0x19, 0x36})), "here");
  Message multicast = ArtNetTo({10, 0, 0, 7, 0x19, 0x36});
  multicast.packet.header.flags |= wsc::flags::kMulticast;
  EXPECT_EQ(Destination(std::move(multicast)), "here");
}

TEST_F(NextHopTest, PassesOnTargetsOutsideItsNetworks) {
  EXPECT_EQ(Destination(ArtNetTo({10, 0, 0, 7, 0x19, 0x36})), "next");
  EXPECT_EQ(Destination(ArtNetTo({192, 168, 2, 7, 0x19, 0x36})), "next");
}

TEST_F(NextHopTest, PassesOnProtocolsWithoutAnOutputHere) {
  EXPECT_EQ(Destination(Forward(wsc::Protocol::kSacn, wsc::Iface::kUdp)),
            "next");
  artnet_.enabled_ = false;
  EXPECT_EQ(Destination(Forward(wsc::Protocol::kArtNet, wsc::Iface::kUdp)),
            "next");
}

TEST_F(NextHopTest, PassesOnWhatTheOutputHasNoDeviceFor) {
  artnet_.reaches = false;
  EXPECT_EQ(Destination(Forward(wsc::Protocol::kArtNet, wsc::Iface::kUdp)),
            "next");
}

TEST_F(NextHopTest, KeepsPacketsThatAskForNoGateway) {
  Message message = Forward(wsc::Protocol::kSacn, wsc::Iface::kUdp);
  message.packet.header.flags &= ~wsc::flags::kGateway;
  EXPECT_THAT(Destination(std::move(message)), testing::HasSubstr("GW = 0"));
}

TEST_F(NextHopTest, TellsTheNextHopThatASourceIsGone) {
  router_.RemoveSource(SourceId{7});
  EXPECT_THAT(next_.removed, testing::ElementsAre(SourceId{7}));
}

TEST(RouterTest, KeepsWhatItCannotReachWithoutANextHop) {
  FakeAdapter artnet(wsc::Protocol::kArtNet, {wsc::Iface::kUdp});
  artnet.reaches = false;
  Router router;
  ASSERT_TRUE(router.Register(artnet).ok());
  ASSERT_TRUE(
      router.Route(Forward(wsc::Protocol::kArtNet, wsc::Iface::kUdp)).ok());
  EXPECT_EQ(artnet.submitted.size(), 1u);
}

}  // namespace
}  // namespace wsc_server

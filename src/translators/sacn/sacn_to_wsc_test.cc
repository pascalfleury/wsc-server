#include "src/translators/sacn/sacn_to_wsc.h"

#include <array>
#include <cstdint>
#include <span>
#include <variant>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/testing/fake_clock.h"
#include "src/memory/frame_pool.h"
#include "src/routing/message.h"
#include "src/routing/router.h"
#include "testing/fake_output_adapter.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;

TEST(ParseSacnInputRouteTest, ReadsMulticastAndUnicastRoutes) {
  EXPECT_EQ(*ParseSacnInputRoute("1:101"),
            (SacnInputRoute{.input_universe = 1,
                            .output_universe = 101,
                            .protocol = wsc::Protocol::kSacn,
                            .iface = wsc::Iface::kUdp,
                            .addr_type = wsc::AddrType::kNone,
                            .addr_data = {},
                            .multicast = true}));
  const SacnInputRoute unicast = *ParseSacnInputRoute("2:5@10.0.0.7");
  EXPECT_EQ(unicast.addr_type, wsc::AddrType::kIpv4);
  EXPECT_THAT(unicast.addr_data, ElementsAre(10, 0, 0, 7, 0x15, 0xC0));
  EXPECT_FALSE(unicast.multicast);
  EXPECT_THAT(ParseSacnInputRoute("2:5@10.0.0.7:6000")->addr_data,
              ElementsAre(10, 0, 0, 7, 0x17, 0x70));
}

TEST(ParseSacnInputRouteTest, ReadsRoutesToEveryDmxOutput) {
  EXPECT_EQ(*ParseSacnInputRoute("1:sacn/101"), *ParseSacnInputRoute("1:101"));
  EXPECT_EQ(*ParseSacnInputRoute("1:artnet/0"),
            (SacnInputRoute{.input_universe = 1,
                            .output_universe = 0,
                            .protocol = wsc::Protocol::kArtNet,
                            .iface = wsc::Iface::kUdp,
                            .addr_type = wsc::AddrType::kNone,
                            .addr_data = {},
                            .multicast = true}));
  const SacnInputRoute node = *ParseSacnInputRoute("1:artnet/32767@10.0.0.7");
  EXPECT_EQ(node.output_universe, 32767);
  EXPECT_THAT(node.addr_data, ElementsAre(10, 0, 0, 7, 0x19, 0x36));
  EXPECT_FALSE(node.multicast);
  EXPECT_EQ(*ParseSacnInputRoute("1:dmx512/3"),
            (SacnInputRoute{.input_universe = 1,
                            .output_universe = 3,
                            .protocol = wsc::Protocol::kDmx512,
                            .iface = wsc::Iface::kUsb,
                            .addr_type = wsc::AddrType::kNone,
                            .addr_data = {},
                            .multicast = false}));
}

TEST(ParseSacnInputRouteTest, RejectsMalformedRoutes) {
  for (const char* bad :
       {"", "1", "0:1", "1:64000", "1:2:3", "a:2", "1:2@", "1:2@10.0.0",
        "1:osc/2", "1:/2", "1:artnet/32768", "1:artnet/", "1:dmx512/65536",
        "1:dmx512/3@10.0.0.7", "artnet/1:2"}) {
    EXPECT_FALSE(ParseSacnInputRoute(bad).ok()) << bad;
  }
}

class SacnToWscTest : public testing::Test {
 protected:
  SacnToWscTest() { EXPECT_TRUE(router_.Register(sacn_).ok()); }

  FakeClock clock_;
  FramePool pool_{clock_};
  FakeOutputAdapter sacn_{wsc::Protocol::kSacn, {wsc::Iface::kUdp}};
  Router router_;
};

TEST_F(SacnToWscTest, RoutesAStreamChannelsPacketPerUniverse) {
  SacnToWsc bridge({*ParseSacnInputRoute("1:101@10.0.0.7")}, router_, pool_);
  constexpr std::array<uint8_t, 3> kSlots = {255, 0, 9};
  bridge.OnUniverse(1, 150, kSlots);

  ASSERT_EQ(sacn_.submitted.size(), 1u);
  const Message& message = sacn_.submitted[0];
  EXPECT_NE(message.source, SourceId::kNone);
  EXPECT_TRUE(message.reply.lock() == nullptr);  // no return path
  const wsc::Packet& packet = message.packet;
  EXPECT_EQ(packet.header.flags & wsc::flags::kMulticast, 0);
  if (!packet.transport) FAIL() << "no transport descriptor";
  EXPECT_THAT(packet.transport->addr_data,
              ElementsAre(10, 0, 0, 7, 0x15, 0xC0));
  ASSERT_EQ(packet.transport->params.size(), 1u);
  EXPECT_EQ(packet.transport->params[0].key, wsc::ParamKey::kPriority);
  EXPECT_THAT(packet.transport->params[0].value, ElementsAre(150));
  const auto& channels = std::get<wsc::StreamChannels>(packet.body);
  EXPECT_EQ(channels.universe, 101);
  EXPECT_EQ(channels.start_channel, 1);
  EXPECT_THAT(channels.values, ElementsAre(255, 0, 9));
  // The views point into the pooled frame, as a session's do.
  const std::span<const uint8_t> frame = message.frame->bytes();
  EXPECT_GE(channels.values.data(), frame.data());
  EXPECT_LE(channels.values.data() + 3, frame.data() + frame.size());
}

TEST_F(SacnToWscTest, RoutesOneUniverseToEveryDmxOutput) {
  FakeOutputAdapter artnet(wsc::Protocol::kArtNet, {wsc::Iface::kUdp});
  FakeOutputAdapter dmx512(wsc::Protocol::kDmx512,
                           {wsc::Iface::kUsb, wsc::Iface::kSerial});
  ASSERT_TRUE(router_.Register(artnet).ok());
  ASSERT_TRUE(router_.Register(dmx512).ok());
  SacnToWsc bridge(
      {*ParseSacnInputRoute("1:101"), *ParseSacnInputRoute("1:artnet/0"),
       *ParseSacnInputRoute("1:dmx512/3")},
      router_, pool_);
  constexpr std::array<uint8_t, 2> kSlots = {7, 8};
  bridge.OnUniverse(1, 100, kSlots);
  const auto carries = [&](uint16_t universe) {
    return ElementsAre(testing::Field(
        &Message::packet,
        testing::Field(
            &wsc::Packet::body,
            testing::VariantWith<wsc::StreamChannels>(testing::AllOf(
                testing::Field(&wsc::StreamChannels::universe, universe),
                testing::Field(&wsc::StreamChannels::values,
                               testing::ElementsAreArray(kSlots)))))));
  };
  EXPECT_THAT(sacn_.submitted, carries(101));
  EXPECT_THAT(artnet.submitted, carries(0));
  EXPECT_THAT(dmx512.submitted, carries(3));
}

TEST_F(SacnToWscTest, EachRouteIsItsOwnSourceAndLeavesOnLoss) {
  SacnToWsc bridge(
      {*ParseSacnInputRoute("1:101"), *ParseSacnInputRoute("1:102"),
       *ParseSacnInputRoute("2:103")},
      router_, pool_);
  EXPECT_THAT(bridge.universes(), ElementsAre(1, 2));
  constexpr std::array<uint8_t, 1> kSlots = {1};
  bridge.OnUniverse(1, 100, kSlots);
  bridge.OnUniverse(7, 100, kSlots);  // not routed
  ASSERT_EQ(sacn_.submitted.size(), 2u);
  const SourceId a = sacn_.submitted[0].source;
  const SourceId b = sacn_.submitted[1].source;
  EXPECT_NE(a, b);
  EXPECT_NE(sacn_.submitted[0].packet.header.flags & wsc::flags::kMulticast, 0);

  bridge.OnUniverseLost(1);
  EXPECT_THAT(sacn_.removed, ElementsAre(a, b));
}

TEST_F(SacnToWscTest, UnroutableUniverseIsOnlyLogged) {
  SacnToWsc bridge({*ParseSacnInputRoute("1:101")}, router_, pool_);
  sacn_.placement = Placement::kOff;  // the router answers CONFIG_ERROR
  constexpr std::array<uint8_t, 1> kSlots = {1};
  bridge.OnUniverse(1, 100, kSlots);
  EXPECT_THAT(sacn_.submitted, IsEmpty());
}

}  // namespace
}  // namespace wsc_server

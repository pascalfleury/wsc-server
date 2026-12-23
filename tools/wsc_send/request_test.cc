#include "tools/wsc_send/request.h"

#include <cstdint>
#include <optional>
#include <span>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/testing/packets.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"

namespace wsc_server::wsc_send {
namespace {

using ::testing::ElementsAre;
using ::testing::HasSubstr;
using ::testing::SizeIs;

TEST(ParseValuesTest, ReadsListsAndRepeats) {
  EXPECT_THAT(*ParseValues("1,2,255"), ElementsAre(1, 2, 255));
  EXPECT_THAT(*ParseValues("7*3,0"), ElementsAre(7, 7, 7, 0));
  EXPECT_THAT(*ParseValues("255*512"), SizeIs(512));
}

TEST(ParseValuesTest, RejectsBadValues) {
  for (const char* bad : {"", "256", "1,,2", "x", "1*2*3", "1*513", "-1"}) {
    EXPECT_FALSE(ParseValues(bad).ok()) << bad;
  }
}

TEST(EncodeChannelsTest, UnicastPacketDecodesForTheSacnAdapter) {
  const absl::StatusOr<std::vector<uint8_t>> bytes = EncodeChannels(
      {.universe = 3,
       .start_channel = 10,
       .values = {1, 2},
       .target =
           UdpTarget{.unicast = wsc::Ipv4AddrData{10, 0, 0, 7, 0x15, 0xC0}},
       .priority = 150},
      42);
  ASSERT_TRUE(bytes.ok()) << bytes.status();
  const wsc::Packet packet = wsc::Decode(*bytes).value();

  EXPECT_EQ(packet.header.id, 42u);
  EXPECT_EQ(packet.header.flags,
            wsc::flags::kTransport | wsc::flags::kGateway | wsc::flags::kAck);
  const auto& body = std::get<wsc::StreamChannels>(packet.body);
  EXPECT_EQ(body.universe, 3);
  EXPECT_EQ(body.start_channel, 10);
  EXPECT_THAT(body.values, ElementsAre(1, 2));
  if (!packet.transport) FAIL() << "no transport descriptor";
  const wsc::TransportDescriptor& td = *packet.transport;
  EXPECT_EQ(td.protocol, wsc::Protocol::kSacn);
  EXPECT_EQ(td.iface, wsc::Iface::kUdp);
  EXPECT_EQ(td.addr_type, wsc::AddrType::kIpv4);
  EXPECT_THAT(td.addr_data, ElementsAre(10, 0, 0, 7, 0x15, 0xC0));
  ASSERT_THAT(td.params, SizeIs(1));
  EXPECT_EQ(td.params[0].key, wsc::ParamKey::kPriority);
  EXPECT_THAT(td.params[0].value, ElementsAre(150));
}

TEST(EncodeChannelsTest, Dmx512GoesToUsbOrSerialPorts) {
  const auto encode = [](std::string_view iface, std::string_view dest) {
    return EncodeChannels({.universe = 3,
                           .start_channel = 1,
                           .values = {9},
                           .target = ParseDmx512Target(iface, dest).value(),
                           .priority = 100},
                          1)
        .value();
  };
  // The decoded descriptor points into the bytes: keep them alive.
  const std::vector<uint8_t> usb_bytes = encode("usb", "0403:6001");
  const std::optional<wsc::TransportDescriptor> usb_td =
      wsc::Decode(usb_bytes).value().transport;
  if (!usb_td) FAIL() << "no transport descriptor";
  const wsc::TransportDescriptor& usb = *usb_td;
  EXPECT_EQ(usb.protocol, wsc::Protocol::kDmx512);
  EXPECT_EQ(usb.iface, wsc::Iface::kUsb);
  EXPECT_EQ(usb.addr_type, wsc::AddrType::kUsb);
  EXPECT_THAT(usb.addr_data, ElementsAre(0x04, 0x03, 0x60, 0x01));
  const std::vector<uint8_t> serial_bytes = encode("serial", "2");
  const std::optional<wsc::TransportDescriptor> serial_td =
      wsc::Decode(serial_bytes).value().transport;
  if (!serial_td) FAIL() << "no transport descriptor";
  const wsc::TransportDescriptor& serial = *serial_td;
  EXPECT_EQ(serial.iface, wsc::Iface::kSerial);
  EXPECT_EQ(serial.addr_type, wsc::AddrType::kSerial);
  EXPECT_THAT(serial.addr_data, ElementsAre(2));
  const std::vector<uint8_t> any_bytes = encode("usb", "");
  const std::optional<wsc::TransportDescriptor> any_td =
      wsc::Decode(any_bytes).value().transport;
  if (!any_td) FAIL() << "no transport descriptor";
  EXPECT_EQ(any_td->addr_type, wsc::AddrType::kNone);
}

TEST(ParseDmx512TargetTest, RejectsBadInput) {
  for (const auto& [iface, dest] :
       std::vector<std::pair<const char*, const char*>>{{"udp", ""},
                                                        {"usb", "403:6001"},
                                                        {"usb", "0403-6001"},
                                                        {"usb", "04g3:6001"},
                                                        {"serial", "256"},
                                                        {"serial", "x"}}) {
    EXPECT_FALSE(ParseDmx512Target(iface, dest).ok()) << iface << " " << dest;
  }
}

TEST(EncodeChannelsTest, ArtNetTargetsTheArtNetAdapter) {
  for (const std::optional<wsc::Ipv4AddrData>& unicast :
       {std::optional(wsc::Ipv4AddrData{10, 0, 0, 9, 0x19, 0x36}),
        std::optional<wsc::Ipv4AddrData>()}) {
    const wsc::Packet packet =
        wsc::Decode(EncodeChannels(
                        {.universe = 0x0201,
                         .start_channel = 1,
                         .values = {9},
                         .target = UdpTarget{.protocol = wsc::Protocol::kArtNet,
                                             .unicast = unicast},
                         .priority = 100},
                        1)
                        .value())
            .value();
    if (!packet.transport) FAIL() << "no transport descriptor";
    EXPECT_EQ(packet.transport->protocol, wsc::Protocol::kArtNet);
    EXPECT_EQ(packet.transport->iface, wsc::Iface::kUdp);
    EXPECT_EQ((packet.header.flags & wsc::flags::kMulticast) != 0,
              !unicast.has_value());
  }
}

TEST(EncodeChannelsTest, WithoutUnicastSetsTheMulticastFlag) {
  const wsc::Packet packet = wsc::Decode(EncodeChannels({.universe = 1,
                                                         .start_channel = 1,
                                                         .values = {9},
                                                         .target = UdpTarget{},
                                                         .priority = 100},
                                                        1)
                                             .value())
                                 .value();
  EXPECT_NE(packet.header.flags & wsc::flags::kMulticast, 0);
  if (!packet.transport) FAIL() << "no transport descriptor";
  EXPECT_EQ(packet.transport->addr_type, wsc::AddrType::kNone);
}

TEST(EncodeKeepaliveTest, IsAKeepaliveQuery) {
  const std::vector<uint8_t> bytes = EncodeKeepalive(5);
  const wsc::Packet packet = wsc::Decode(bytes).value();
  EXPECT_EQ(packet.header.id, 5u);
  EXPECT_EQ(std::get<wsc::StateQuery>(packet.body).type,
            wsc::QueryType::kKeepalive);
}

TEST(CheckReplyTest, AcceptsOnlyASuccessAnswerToOurId) {
  auto answer = [](uint32_t query_id, wsc::AnswerStatus status) {
    return EncodeOrDie({.header = {.flags = 0, .id = 100},
                        .transport = std::nullopt,
                        .body = wsc::StateAnswer{.query_id = query_id,
                                                 .status = status,
                                                 .format = {},
                                                 .data = {}}});
  };
  EXPECT_TRUE(CheckReply(answer(7, wsc::AnswerStatus::kSuccess), 7).ok());
  EXPECT_FALSE(CheckReply(answer(8, wsc::AnswerStatus::kSuccess), 7).ok());
  EXPECT_FALSE(CheckReply(answer(7, wsc::AnswerStatus::kBusy), 7).ok());
}

TEST(IsFeedbackTest, TellsFeedbackFromReplies) {
  const auto answer = [](uint32_t query_id) {
    return EncodeOrDie(
        {.header = {.flags = 0, .id = 100},
         .transport = std::nullopt,
         .body = wsc::StateAnswer{.query_id = query_id,
                                  .status = wsc::AnswerStatus::kSuccess,
                                  .format = {},
                                  .data = {}}});
  };
  EXPECT_TRUE(IsFeedback(answer(0)));
  EXPECT_FALSE(IsFeedback(answer(7)));
  EXPECT_FALSE(IsFeedback(std::vector<uint8_t>(30, 0xAB)));
}

TEST(CheckReplyTest, ReportsStateErrorCodeAndMessage) {
  const std::vector<uint8_t> error =
      EncodeOrDie({.header = {.flags = 0, .id = 7},
                   .transport = std::nullopt,
                   .body = wsc::StateError{.code = wsc::ErrorCode::kNoRoute,
                                           .message = "no adapter",
                                           .context = "{}"}});
  const absl::Status status = CheckReply(error, 7);
  EXPECT_THAT(status.message(), HasSubstr("0x0009"));
  EXPECT_THAT(status.message(), HasSubstr("no adapter"));
}

TEST(CheckReplyTest, RejectsGarbage) {
  const std::vector<uint8_t> garbage(30, 0xAB);
  EXPECT_FALSE(CheckReply(garbage, 1).ok());
}

}  // namespace
}  // namespace wsc_server::wsc_send

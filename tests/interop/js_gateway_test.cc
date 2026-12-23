// Our WSC packets and WebRTC signalling against the upstream JS gateway,
// which js_interop_test.py starts: --url is its signalling endpoint.
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/strings/str_cat.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/packet.h"
#include "libwsc/testing/packets.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "rtc/rtc.h"
#include "src/artnet/artnet.h"
#include "src/common/host_port.h"
#include "tests/rtc_client.h"

ABSL_FLAG(std::string, url, "", "The gateway: ws://host:port/ws.");

namespace wsc_server {
namespace {

constexpr std::string_view kQueries = "WSC!DC:STATE_QUERY";
constexpr std::string_view kAnswers = "WSC!DC:STATE_ANSWER";
constexpr std::string_view kChannels = "WSC!DC:STREAM_CHANNELS";

class JsGatewayTest : public testing::Test {
 protected:
  void SetUp() override { ASSERT_TRUE(client_.WaitOpen(3)); }

  RtcClient client_{
      absl::GetFlag(FLAGS_url),
      {std::string(kQueries), std::string(kAnswers), std::string(kChannels)}};
};

TEST_F(JsGatewayTest, AnswersOurKeepalive) {
  client_.Send(kQueries, Keepalive(42));
  ASSERT_TRUE(client_.WaitReceived(1));
  const auto [label, bytes] = client_.Received(0);
  EXPECT_EQ(label, kAnswers);
  const auto reply = wsc::Decode(bytes);
  ASSERT_TRUE(reply.ok()) << reply.status();
  EXPECT_THAT(reply->body,
              testing::VariantWith<wsc::StateAnswer>(testing::Field(
                  &wsc::StateAnswer::status, wsc::AnswerStatus::kSuccess)));
}

TEST_F(JsGatewayTest, SendsOurChannelsAsArtNet) {
  asio::io_context io;
  asio::ip::udp::socket node(io, {asio::ip::make_address_v4("127.0.0.1"), 0});
  node.non_blocking(true);
  std::vector<uint8_t> values(512);
  for (size_t i = 0; i < values.size(); ++i) {
    values[i] = static_cast<uint8_t>(i);
  }
  const auto address =
      ParseIpv4AddrData("127.0.0.1", node.local_endpoint().port());
  ASSERT_TRUE(address.ok()) << address.status();
  client_.Send(
      kChannels,
      EncodeOrDie(
          {.header = {.flags = wsc::flags::kTransport | wsc::flags::kGateway,
                      .id = 1},
           .transport =
               wsc::TransportDescriptor{.protocol = wsc::Protocol::kArtNet,
                                        .iface = wsc::Iface::kUdp,
                                        .addr_type = wsc::AddrType::kIpv4,
                                        .addr_data = *address,
                                        .params = {}},
           .body = wsc::StreamChannels{
               .universe = 291, .start_channel = 1, .values = values}}));

  std::vector<uint8_t> packet(1500);
  size_t size = 0;
  const absl::Time deadline = absl::Now() + kRtcWait;
  while (size == 0 && absl::Now() < deadline) {
    asio::error_code ec;
    size = node.receive(asio::buffer(packet), 0, ec);
    if (ec) absl::SleepFor(absl::Milliseconds(5));
  }
  ASSERT_EQ(size, artnet::kMaxDmxPacketSize);
  EXPECT_EQ(packet[14] | (packet[15] << 8), 291);  // SubUni, Net
  EXPECT_THAT(std::span(packet).subspan(artnet::kDmxHeaderSize, values.size()),
              testing::ElementsAreArray(values));
}

}  // namespace
}  // namespace wsc_server

int main(int argc, char** argv) {
  testing::InitGoogleMock(&argc, argv);
  absl::ParseCommandLine(argc, argv);
  const int result = RUN_ALL_TESTS();
  rtcCleanup();  // joins libdatachannel's threads before static destructors
  return result;
}

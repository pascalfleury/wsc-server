// Real sockets over loopback (CODING.org: only in tests/): the Art-Net output
// and the Art-Net listener.
#include <array>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/frame.h"
#include "src/artnet/artnet.h"
#include "src/metrics/metrics.h"
#include "src/outputs/artnet/artnet_adapter.h"
#include "src/outputs/artnet/artnet_listener.h"
#include "src/outputs/udp_sender.h"
#include "src/routing/message.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;

// A loopback UDP socket on a free port.
asio::ip::udp::socket LoopbackSocket(asio::io_context& io) {
  asio::ip::udp::socket socket(io);
  asio::error_code ec;
  EXPECT_FALSE(socket.open(asio::ip::udp::v4(), ec)) << ec.message();
  EXPECT_FALSE(socket.bind({asio::ip::make_address_v4("127.0.0.1"), 0}, ec))
      << ec.message();
  EXPECT_FALSE(socket.non_blocking(true, ec)) << ec.message();
  return socket;
}

// The next datagram on `socket`, waiting up to `wait`.
std::optional<std::vector<uint8_t>> Receive(
    asio::ip::udp::socket& socket,
    std::chrono::milliseconds wait = std::chrono::seconds(5)) {
  std::array<uint8_t, 1500> buffer{};
  const auto deadline = std::chrono::steady_clock::now() + wait;
  while (std::chrono::steady_clock::now() < deadline) {
    asio::error_code ec;
    const size_t n = socket.receive(asio::buffer(buffer), 0, ec);
    if (!ec) return std::vector<uint8_t>(buffer.begin(), buffer.begin() + n);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return std::nullopt;
}

TEST(ArtNetOutputTest, ChannelsComeOutAsArtDmx) {
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  const SystemClock clock;
  asio::ip::udp::socket node = LoopbackSocket(io);  // the Art-Net node
  const uint16_t node_port = node.local_endpoint().port();
  auto udp = UdpSender::Create(io);
  ASSERT_TRUE(udp.ok()) << udp.status();
  Metrics metrics;
  ArtNetAdapter output(io.get_executor(), clock, {}, **udp, metrics);
  EXPECT_EQ(output.protocols().front(), wsc::Protocol::kArtNet);
  std::jthread runner([&io] { io.run(); });

  const std::array<uint8_t, 6> address = {
      127,
      0,
      0,
      1,
      static_cast<uint8_t>(node_port >> 8),
      static_cast<uint8_t>(node_port & 0xFF)};
  constexpr std::array<uint8_t, 3> kLevels = {255, 128, 7};
  Message message;
  message.frame = std::make_shared<Frame>(1);
  message.packet.header.flags = wsc::flags::kTransport | wsc::flags::kGateway;
  message.packet.body = wsc::StreamChannels{
      .universe = 0x0201, .start_channel = 1, .values = kLevels};
  message.packet.transport =
      wsc::TransportDescriptor{.protocol = wsc::Protocol::kArtNet,
                               .iface = wsc::Iface::kUdp,
                               .addr_type = wsc::AddrType::kIpv4,
                               .addr_data = address,
                               .params = {}};
  output.Submit(message);

  const std::optional<std::vector<uint8_t>> out = Receive(node);
  work.reset();
  io.stop();
  runner.join();

  if (!out) FAIL() << "no ArtDmx within 5 s";
  ASSERT_EQ(out->size(), artnet::kMaxDmxPacketSize);
  EXPECT_THAT(std::span(*out).subspan(8, 2), ElementsAre(0x00, 0x50));
  EXPECT_THAT(std::span(*out).subspan(14, 2), ElementsAre(0x01, 0x02));
  EXPECT_THAT(std::span(*out).subspan(18, 4), ElementsAre(255, 128, 7, 0));
}

TEST(ArtNetOutputTest, AnswersArtPollWithArtPollReply) {
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  asio::ip::udp::socket controller = LoopbackSocket(io);
  auto responder = ArtNetListener::Create(
      io.get_executor(), {.port = 0,
                          .reply_port = controller.local_endpoint().port(),
                          .poll_to = {},
                          .strict = false,
                          .short_name = "test-server",
                          .long_name = "wsc-server test"});
  ASSERT_TRUE(responder.ok()) << responder.status();
  (*responder)->Start();
  std::jthread runner([&io] { io.run(); });

  constexpr std::array<uint8_t, 14> kArtPoll = {
      'A', 'r', 't', '-', 'N', 'e', 't', 0, 0x00, 0x20, 0, 14, 0, 0};
  asio::error_code ec;
  controller.send_to(
      asio::buffer(kArtPoll),
      {asio::ip::make_address_v4("127.0.0.1"), (*responder)->port()}, 0, ec);
  ASSERT_FALSE(ec) << ec.message();

  const std::optional<std::vector<uint8_t>> reply = Receive(controller);
  work.reset();
  io.stop();
  runner.join();

  if (!reply) FAIL() << "no ArtPollReply within 5 s";
  ASSERT_EQ(reply->size(), artnet::kPollReplySize);
  const std::vector<uint8_t>& r = *reply;
  EXPECT_THAT(std::span(r).subspan(8, 2), ElementsAre(0x00, 0x21));
  EXPECT_THAT(std::span(r).subspan(10, 4), ElementsAre(127, 0, 0, 1));
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(&r[26])), "test-server");
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(&r[44])),
            "wsc-server test");
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(&r[108])),
            "#0001 [0001] wsc-server running");
}

// The listener polls the network only while active, and reports the node
// that answers.
TEST(ArtNetOutputTest, PollsWhileActiveAndReportsTheNodesThatAnswer) {
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  asio::ip::udp::socket node = LoopbackSocket(io);
  std::promise<artnet::Node> reported;
  auto listener = ArtNetListener::Create(
      io.get_executor(), {.port = 0,
                          .reply_port = 0,
                          .poll_to = {{.address = {127, 0, 0, 1},
                                       .port = node.local_endpoint().port()}},
                          .poll_interval = absl::Milliseconds(400),
                          .strict = false,
                          .short_name = "s",
                          .long_name = "l"});
  ASSERT_TRUE(listener.ok()) << listener.status();
  // Too long for a datagram: whoever sends hears that it did not go.
  EXPECT_FALSE((*listener)
                   ->Send({.address = {127, 0, 0, 1}, .port = 9},
                          std::vector<uint8_t>(70000))
                   .ok());
  (*listener)->Start({.on_node = [&reported](const artnet::Node& n) {
    reported.set_value(n);
  }});
  std::jthread runner([&io] { io.run(); });

  const bool polled_idle =
      Receive(node, std::chrono::milliseconds(300)).has_value();
  (*listener)->SetActive(true);
  const std::optional<std::vector<uint8_t>> poll = Receive(node);
  const bool polled_again =
      Receive(node, std::chrono::milliseconds(2000)).has_value();
  std::array<uint8_t, artnet::kPollReplySize> reply{};
  asio::error_code ec;
  // A broadcast ArtPoll reaches its sender too, which answers it: the server
  // is no node of its own.
  ASSERT_TRUE(artnet::EncodePollReply({.ip = {127, 0, 0, 1},
                                       .short_name = "s",
                                       .long_name = "l",
                                       .node_report = ""},
                                      reply)
                  .ok());
  node.send_to(asio::buffer(reply),
               {asio::ip::make_address_v4("127.0.0.1"), (*listener)->port()}, 0,
               ec);
  ASSERT_FALSE(ec) << ec.message();
  ASSERT_TRUE(artnet::EncodePollReply({.ip = {127, 0, 0, 1},
                                       .short_name = "node",
                                       .long_name = "node",
                                       .node_report = ""},
                                      reply)
                  .ok());
  reply[174] = 0x80;  // one output port,
  reply[190] = 0x03;  // at Port-Address 3
  node.send_to(asio::buffer(reply),
               {asio::ip::make_address_v4("127.0.0.1"), (*listener)->port()}, 0,
               ec);
  ASSERT_FALSE(ec) << ec.message();
  std::future<artnet::Node> got = reported.get_future();
  const bool answered =
      got.wait_for(std::chrono::seconds(5)) == std::future_status::ready;
  (*listener)->SetActive(false);
  // One may be on its way already.
  while (Receive(node, std::chrono::milliseconds(50))) {
  }
  const bool polled_after =
      Receive(node, std::chrono::milliseconds(700)).has_value();
  work.reset();
  io.stop();
  runner.join();

  EXPECT_FALSE(polled_idle) << "polled before any stream";
  EXPECT_TRUE(polled_again) << "not polled at the interval";
  EXPECT_FALSE(polled_after) << "polled after the last stream";
  if (!poll) FAIL() << "no ArtPoll within 5 s";
  EXPECT_THAT(std::span(*poll).subspan(8, 2), ElementsAre(0x00, 0x20));
  ASSERT_TRUE(answered) << "the node was not reported";
  const artnet::Node n = got.get();
  EXPECT_THAT(n.ip, ElementsAre(127, 0, 0, 1));
  EXPECT_THAT(n.port_addresses, ElementsAre(3));
}

// Strict: a targeted ArtPoll gets no reply (the server has no ports), a
// plain one gets its reply after the random delay.
TEST(ArtNetOutputTest, StrictIgnoresTargetedArtPoll) {
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  asio::ip::udp::socket controller = LoopbackSocket(io);
  auto listener = ArtNetListener::Create(
      io.get_executor(), {.port = 0,
                          .reply_port = controller.local_endpoint().port(),
                          .poll_to = {},
                          .strict = true,
                          .short_name = "s",
                          .long_name = "l"});
  ASSERT_TRUE(listener.ok()) << listener.status();
  (*listener)->Start();
  std::jthread runner([&io] { io.run(); });

  std::array<uint8_t, 14> poll = {'A',
                                  'r',
                                  't',
                                  '-',
                                  'N',
                                  'e',
                                  't',
                                  0,
                                  0x00,
                                  0x20,
                                  0,
                                  14,
                                  artnet::kPollFlagTargeted,
                                  0};
  const asio::ip::udp::endpoint to{asio::ip::make_address_v4("127.0.0.1"),
                                   (*listener)->port()};
  asio::error_code ec;
  controller.send_to(asio::buffer(poll), to, 0, ec);
  ASSERT_FALSE(ec) << ec.message();
  poll[12] = 0;  // not targeted
  controller.send_to(asio::buffer(poll), to, 0, ec);
  ASSERT_FALSE(ec) << ec.message();

  const std::optional<std::vector<uint8_t>> first = Receive(controller);
  std::this_thread::sleep_for(std::chrono::milliseconds(1100));
  std::array<uint8_t, 1500> more{};
  controller.receive(asio::buffer(more), 0, ec);  // non-blocking
  const bool second = !ec;
  work.reset();
  io.stop();
  runner.join();

  if (!first) FAIL() << "no ArtPollReply within 5 s";
  EXPECT_THAT(std::span(*first).subspan(8, 2), ElementsAre(0x00, 0x21));
  EXPECT_FALSE(second) << "the targeted ArtPoll got a reply too";
}

}  // namespace
}  // namespace wsc_server

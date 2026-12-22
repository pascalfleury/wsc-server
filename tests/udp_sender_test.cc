// Real sockets over loopback (CODING.org: only in tests/).
#include "src/outputs/udp_sender.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <thread>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc_server/asio.h"
#include "src/outputs/datagram_sender.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;

TEST(UdpSenderTest, DeliversADatagramOverLoopback) {
  asio::io_context io;
  asio::ip::udp::socket receiver(io);
  asio::error_code ec;
  ASSERT_FALSE(receiver.open(asio::ip::udp::v4(), ec));
  ASSERT_FALSE(receiver.bind({asio::ip::make_address_v4("127.0.0.1"), 0}, ec));
  const uint16_t port = receiver.local_endpoint().port();

  absl::StatusOr<std::unique_ptr<UdpSender>> sender = UdpSender::Create(io);
  ASSERT_TRUE(sender.ok()) << sender.status();
  constexpr std::array<uint8_t, 3> kDatagram = {1, 2, 3};
  ASSERT_TRUE((*sender)->Send({{127, 0, 0, 1}, port}, kDatagram).ok());

  std::array<uint8_t, 16> buffer{};
  asio::ip::udp::endpoint from;
  const size_t n = receiver.receive_from(asio::buffer(buffer), from, 0, ec);
  ASSERT_FALSE(ec) << ec.message();
  EXPECT_THAT(std::span(buffer).first(n), ElementsAre(1, 2, 3));
}

// sACN multicast goes out on the interfaces it is given, not only on the
// one with the default route.
TEST(UdpSenderTest, SendsMulticastOnTheGivenInterfaces) {
  asio::io_context io;
  asio::ip::udp::socket receiver(io);
  asio::error_code ec;
  const asio::ip::address_v4 loopback = asio::ip::make_address_v4("127.0.0.1");
  const asio::ip::address_v4 group = asio::ip::make_address_v4("239.255.0.7");
  ASSERT_FALSE(receiver.open(asio::ip::udp::v4(), ec));
  ASSERT_FALSE(receiver.bind({asio::ip::address_v4::any(), 0}, ec));
  ASSERT_FALSE(
      receiver.set_option(asio::ip::multicast::join_group(group, loopback), ec))
      << ec.message();
  const uint16_t port = receiver.local_endpoint().port();

  const std::vector<std::array<uint8_t, 4>> interfaces = {{127, 0, 0, 1}};
  absl::StatusOr<std::unique_ptr<UdpSender>> sender =
      UdpSender::Create(io, interfaces);
  ASSERT_TRUE(sender.ok()) << sender.status();
  constexpr std::array<uint8_t, 1> kDatagram = {9};
  const absl::Status sent =
      (*sender)->Send({.address = {239, 255, 0, 7}, .port = port}, kDatagram);
  ASSERT_TRUE(sent.ok()) << sent;

  ASSERT_FALSE(receiver.non_blocking(true, ec));
  std::array<uint8_t, 16> buffer{};
  size_t n = 0;
  for (int i = 0; i < 200; ++i) {
    n = receiver.receive(asio::buffer(buffer), 0, ec);
    if (!ec) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  ASSERT_FALSE(ec) << ec.message();
  EXPECT_THAT(std::span(buffer).first(n), ElementsAre(9));
}

// An interface may go between the listing and the opening of its socket: the
// others still send.
TEST(UdpSenderTest, LeavesOutAnInterfaceThatIsGone) {
  asio::io_context io;
  // TEST-NET-1: no interface has it.
  const std::vector<std::array<uint8_t, 4>> interfaces = {{192, 0, 2, 1},
                                                          {127, 0, 0, 1}};
  absl::StatusOr<std::unique_ptr<UdpSender>> sender =
      UdpSender::Create(io, interfaces);
  ASSERT_TRUE(sender.ok()) << sender.status();
  constexpr std::array<uint8_t, 1> kDatagram = {9};
  const absl::Status sent =
      (*sender)->Send({.address = {239, 255, 0, 7}, .port = 5568}, kDatagram);
  EXPECT_TRUE(sent.ok()) << sent;
}

TEST(UdpSenderTest, FollowsAChangeOfTheInterfaces) {
  asio::io_context io;
  asio::ip::udp::socket receiver(io);
  asio::error_code ec;
  const asio::ip::address_v4 loopback = asio::ip::make_address_v4("127.0.0.1");
  const asio::ip::address_v4 group = asio::ip::make_address_v4("239.255.0.8");
  ASSERT_FALSE(receiver.open(asio::ip::udp::v4(), ec));
  ASSERT_FALSE(receiver.bind({asio::ip::address_v4::any(), 0}, ec));
  ASSERT_FALSE(receiver.set_option(
      asio::ip::multicast::join_group(group, loopback), ec));
  const Ipv4Endpoint to = {.address = {239, 255, 0, 8},
                           .port = receiver.local_endpoint().port()};
  constexpr std::array<uint8_t, 1> kDatagram = {9};

  // The only one named is missing: nothing goes out anywhere else.
  const auto sender =
      UdpSender::Create(io, std::vector<std::array<uint8_t, 4>>{});
  ASSERT_TRUE(sender.ok()) << sender.status();
  EXPECT_FALSE((*sender)->Send(to, kDatagram).ok());

  (*sender)->SetMulticastInterfaces(
      std::vector<std::array<uint8_t, 4>>{{127, 0, 0, 1}});
  const absl::Status sent = (*sender)->Send(to, kDatagram);
  ASSERT_TRUE(sent.ok()) << sent;
  std::array<uint8_t, 16> buffer{};
  EXPECT_EQ(receiver.receive(asio::buffer(buffer), 0, ec), 1u);
}

#ifdef __linux__
// Art-Net broadcasts (MC flag, ArtSync). Linux refuses a broadcast without
// SO_BROADCAST; loopback's broadcast address shows it without a network.
TEST(UdpSenderTest, MayBroadcast) {
  asio::io_context io;
  asio::ip::udp::socket receiver(io);
  asio::error_code ec;
  ASSERT_FALSE(receiver.open(asio::ip::udp::v4(), ec));
  ASSERT_FALSE(receiver.bind({asio::ip::address_v4::any(), 0}, ec));
  const uint16_t port = receiver.local_endpoint().port();

  absl::StatusOr<std::unique_ptr<UdpSender>> sender = UdpSender::Create(io);
  ASSERT_TRUE(sender.ok()) << sender.status();
  constexpr std::array<uint8_t, 1> kDatagram = {7};
  const absl::Status sent = (*sender)->Send(
      {.address = {127, 255, 255, 255}, .port = port}, kDatagram);
  ASSERT_TRUE(sent.ok()) << sent;

  std::array<uint8_t, 16> buffer{};
  asio::ip::udp::endpoint from;
  const size_t n = receiver.receive_from(asio::buffer(buffer), from, 0, ec);
  ASSERT_FALSE(ec) << ec.message();
  EXPECT_THAT(std::span(buffer).first(n), ElementsAre(7));
}
#endif  // __linux__

}  // namespace
}  // namespace wsc_server

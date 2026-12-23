#include "src/outputs/multicast_receiver.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <tuple>
#include <utility>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc_server/asio.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;

constexpr MulticastReceiver::Address kLoopback = {127, 0, 0, 1};
constexpr MulticastReceiver::Address kGroup = {239, 255, 0, 1};

class MulticastReceiverTest : public testing::Test {
 protected:
  std::unique_ptr<MulticastReceiver> Open(MulticastInterfaces interfaces) {
    return *MulticastReceiver::Create(
        asio::make_strand(io_.get_executor()),
        {.what = "test",
         .interfaces = std::move(interfaces),
         .retry = std::chrono::milliseconds(20)},
        [this](std::span<const uint8_t> datagram, const auto& from) {
          EXPECT_EQ(from, kLoopback);
          got_.emplace_back(datagram.begin(), datagram.end());
        });
  }

  // Runs the receiver until `done`, for up to 5 s.
  bool RunUntil(const std::function<bool()>& done) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    while (!done() && std::chrono::steady_clock::now() < end) {
      io_.restart();
      io_.run_for(std::chrono::milliseconds(5));
    }
    return done();
  }

  void Send(const MulticastReceiver::Address& to, uint16_t port, uint8_t byte) {
    asio::error_code ec;
    std::ignore = sender_.set_option(asio::ip::multicast::outbound_interface(
                                         asio::ip::address_v4(kLoopback)),
                                     ec);
    const std::array<uint8_t, 1> data = {byte};
    sender_.send_to(asio::buffer(data), {asio::ip::address_v4(to), port}, 0,
                    ec);
    EXPECT_FALSE(ec) << ec.message();
  }

  asio::io_context io_;
  asio::ip::udp::socket sender_{io_, asio::ip::udp::v4()};
  std::vector<std::vector<uint8_t>> got_;
};

TEST_F(MulticastReceiverTest, FollowsTheInterfaces) {
  const auto receiver = Open(MulticastInterfaces({}));  // none
  receiver->Join(kGroup);
  receiver->Start();
  io_.run_for(std::chrono::milliseconds(5));
  receiver->SetInterfaces(MulticastInterfaces({kLoopback}));
  io_.restart();
  io_.run_for(std::chrono::milliseconds(5));
  Send(kGroup, receiver->port(), 7);
  EXPECT_TRUE(RunUntil([this] { return !got_.empty(); }));
  EXPECT_THAT(got_, ElementsAre(ElementsAre(7)));
}

// Linux allows 20 groups per socket by default; more are joined all the same.
TEST_F(MulticastReceiverTest, JoinsManyGroups) {
  const auto receiver = Open(MulticastInterfaces({kLoopback}));
  for (uint8_t i = 1; i <= 30; ++i) receiver->Join({239, 255, 0, i});
  EXPECT_EQ(receiver->joined(), 30u);
}

// Another program has the port for itself just then.
TEST_F(MulticastReceiverTest, OpensThePortAgainLater) {
#if !defined(__linux__)
  GTEST_SKIP() << "takes the port the way Linux allows";
#endif
  const auto receiver = Open(MulticastInterfaces({kLoopback}));
  receiver->Start();
  std::optional<asio::ip::udp::socket> other(std::in_place, io_,
                                             asio::ip::udp::v4());
  asio::error_code ec;
  std::ignore = other->set_option(asio::socket_base::reuse_address(true), ec);
  std::ignore =
      other->bind({asio::ip::address_v4::any(), receiver->port()}, ec);
  ASSERT_FALSE(ec) << ec.message();
  std::ignore = other->set_option(asio::socket_base::reuse_address(false), ec);

  receiver->SetInterfaces(MulticastInterfaces({kLoopback}));
  io_.run_for(std::chrono::milliseconds(50));
  EXPECT_TRUE(got_.empty());
  other.reset();
  EXPECT_TRUE(RunUntil([&] {
    Send(kLoopback, receiver->port(), 9);
    return !got_.empty();
  }));
}

}  // namespace
}  // namespace wsc_server

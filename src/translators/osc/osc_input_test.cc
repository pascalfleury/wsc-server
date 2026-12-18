#include "src/translators/osc/osc_input.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "gtest/gtest.h"
#include "libwsc_server/asio.h"
#include "src/feedback/feedback.h"
#include "src/osc/osc.h"

namespace wsc_server {
namespace {

TEST(OscInputTest, PublishesWhatArrivesAndSkipsWhatIsNoOsc) {
  asio::io_context io;
  std::vector<Feedback> published;
  const absl::StatusOr<std::unique_ptr<OscInput>> input = OscInput::Create(
      io.get_executor(), 0, {}, 64,
      [&](Feedback feedback) { published.push_back(std::move(feedback)); });
  ASSERT_TRUE(input.ok()) << input.status();
  (*input)->Start();

  asio::ip::udp::socket device(io, {asio::ip::udp::v4(), 0});
  const asio::ip::udp::endpoint to(asio::ip::address_v4::loopback(),
                                   (*input)->port());
  asio::error_code ec;
  device.send_to(asio::buffer(std::string("no OSC")), to, 0, ec);
  std::vector<uint8_t> long_path;  // over the 64 bytes: dropped
  osc::Encode("/" + std::string(64, 'x'), std::nullopt, long_path);
  device.send_to(asio::buffer(long_path), to, 0, ec);
  std::vector<uint8_t> message;
  osc::Encode("/lighting/cue/42/START", std::nullopt, message);
  device.send_to(asio::buffer(message), to, 0, ec);
  ASSERT_FALSE(ec) << ec.message();
  for (int i = 0; i < 100 && published.empty(); ++i) {
    io.run_for(std::chrono::milliseconds(50));
  }
  ASSERT_EQ(published.size(), 1u);
  EXPECT_EQ(published[0].address, "lighting.cue.42");
  EXPECT_EQ(published[0].message["from"], "127.0.0.1");
}

TEST(OscInputTest, FailsWhenThePortIsTaken) {
  asio::io_context io;
  const auto first =
      OscInput::Create(io.get_executor(), 0, {}, 64, [](const Feedback&) {});
  ASSERT_TRUE(first.ok());
  EXPECT_FALSE(OscInput::Create(io.get_executor(), (*first)->port(), {}, 64,
                                [](const Feedback&) {})
                   .ok());
}

}  // namespace
}  // namespace wsc_server

// The phase 4 milestone over loopback (CODING.org: real sockets only in
// tests/): a console's E1.31 universe goes in, through the router and the
// arbiter, and comes out as another sACN universe.
#include "src/translators/sacn/sacn_input.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <thread>
#include <variant>
#include <vector>

#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"
#include "src/memory/frame_pool.h"
#include "src/metrics/metrics.h"
#include "src/outputs/sacn/sacn_adapter.h"
#include "src/outputs/sacn/sacn_streams.h"
#include "src/outputs/udp_sender.h"
#include "src/routing/router.h"
#include "src/translators/sacn/sacn_to_wsc.h"
#include "testing/fake_output_adapter.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;

const Uuid kConsole =
    Uuid::Parse("11111111-2222-4333-8444-555555555555").value();
const Uuid kServerCid =
    Uuid::Parse("35797cde-3def-48f8-bb5a-19713477591e").value();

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

// The next E1.31 data packet on `socket`, waiting up to 5 s.
std::optional<std::vector<uint8_t>> ReceiveData(asio::ip::udp::socket& socket) {
  std::array<uint8_t, 1500> buffer{};
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (std::chrono::steady_clock::now() < deadline) {
    asio::error_code ec;
    const size_t n = socket.receive(asio::buffer(buffer), 0, ec);
    if (!ec) return std::vector<uint8_t>(buffer.begin(), buffer.begin() + n);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return std::nullopt;
}

TEST(SacnInputTest, ConsoleUniverseComesOutAsTheRoutedUniverse) {
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  const SystemClock clock;
  FramePool pool(clock);
  Router router;

  asio::ip::udp::socket viewer = LoopbackSocket(io);  // the sACN receiver
  const uint16_t viewer_port = viewer.local_endpoint().port();
  auto udp = UdpSender::Create(io);
  ASSERT_TRUE(udp.ok()) << udp.status();
  Metrics metrics;
  SacnAdapter output(io.get_executor(), clock, {.cid = kServerCid}, **udp,
                     metrics);
  ASSERT_TRUE(router.Register(output).ok());

  auto route =
      ParseSacnInputRoute(absl::StrCat("1:101@127.0.0.1:", viewer_port));
  ASSERT_TRUE(route.ok()) << route.status();
  auto input = SacnInput::Create(io.get_executor(), clock,
                                 {.routes = {*route},
                                  .interface_address = {},
                                  .port = 0,
                                  .own_cids = {kServerCid}},
                                 router, pool);
  ASSERT_TRUE(input.ok()) << input.status();
  (*input)->Start();
  io.run_for(std::chrono::milliseconds(10));  // receives
  (*input)->JoinAgain();                      // the network changes
  io.run_for(std::chrono::milliseconds(10));
  std::jthread runner([&io] { io.run(); });

  asio::ip::udp::socket console = LoopbackSocket(io);
  std::array<uint8_t, e131::kMaxPacketSize> packet{};
  constexpr std::array<uint8_t, 3> kLevels = {255, 128, 7};
  const size_t size = e131::Encode({.cid = kConsole,
                                    .source_name = "console",
                                    .priority = 120,
                                    .sync_address = 0,
                                    .sequence = 0,
                                    .options = 0,
                                    .universe = 1,
                                    .slots = kLevels},
                                   packet)
                          .value();
  asio::error_code ec;
  console.send_to(asio::buffer(packet.data(), size),
                  {asio::ip::make_address_v4("127.0.0.1"), (*input)->port()}, 0,
                  ec);
  ASSERT_FALSE(ec) << ec.message();

  const std::optional<std::vector<uint8_t>> out = ReceiveData(viewer);
  work.reset();
  io.stop();
  runner.join();

  if (!out) FAIL() << "no sACN output within 5 s";
  const auto decoded = e131::Decode(*out);
  ASSERT_TRUE(decoded.ok()) << decoded.status();
  const auto& data = std::get<e131::DataPacket>(*decoded);
  EXPECT_EQ(data.universe, 101);
  EXPECT_EQ(data.cid, kServerCid);
  EXPECT_EQ(data.priority, 120);  // the console's priority carries over
  ASSERT_EQ(data.slots.size(), 512u);
  EXPECT_THAT(data.slots.first(4), ElementsAre(255, 128, 7, 0));
}

// A console that goes silent is lost after 2.5 s by the input's own timer,
// with no packet to notice it: the output hears that the source is gone.
TEST(SacnInputTest, LosesASilentConsoleByItsTimer) {
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  const SystemClock clock;
  FramePool pool(clock);
  Router router;
  FakeOutputAdapter output(wsc::Protocol::kSacn, {wsc::Iface::kUdp});
  ASSERT_TRUE(router.Register(output).ok());
  auto route = ParseSacnInputRoute("1:101");
  ASSERT_TRUE(route.ok()) << route.status();
  auto input = SacnInput::Create(
      io.get_executor(), clock,
      {.routes = {*route}, .interface_address = {}, .port = 0, .own_cids = {}},
      router, pool);
  ASSERT_TRUE(input.ok()) << input.status();
  (*input)->Start();
  std::jthread runner([&io] { io.run(); });

  asio::ip::udp::socket console = LoopbackSocket(io);
  std::array<uint8_t, e131::kMaxPacketSize> packet{};
  constexpr std::array<uint8_t, 1> kLevel = {255};
  const size_t size = e131::Encode({.cid = kConsole,
                                    .source_name = "console",
                                    .priority = 100,
                                    .sync_address = 0,
                                    .sequence = 0,
                                    .options = 0,
                                    .universe = 1,
                                    .slots = kLevel},
                                   packet)
                          .value();
  asio::error_code ec;
  console.send_to(asio::buffer(packet.data(), size),
                  {asio::ip::make_address_v4("127.0.0.1"), (*input)->port()}, 0,
                  ec);
  ASSERT_FALSE(ec) << ec.message();

  const auto deadline = absl::Now() + absl::Seconds(5);
  while (absl::Now() < deadline && output.Removed().empty()) {
    absl::SleepFor(absl::Milliseconds(20));
  }
  const size_t submitted = output.SubmittedCount();
  const size_t removed = output.Removed().size();
  work.reset();
  io.stop();
  runner.join();
  EXPECT_EQ(submitted, 1u);
  EXPECT_EQ(removed, 1u);
}

// Linux allows 20 groups per socket by default; more universes than that
// are joined all the same.
TEST(SacnInputTest, JoinsTheGroupsOfManyUniverses) {
  asio::io_context io;
  const SystemClock clock;
  FramePool pool(clock);
  Router router;
  std::vector<SacnInputRoute> routes;
  for (int universe = 1; universe <= 30; ++universe) {
    auto route = ParseSacnInputRoute(absl::StrCat(universe, ":", universe));
    ASSERT_TRUE(route.ok()) << route.status();
    routes.push_back(*route);
  }
  auto input = SacnInput::Create(io.get_executor(), clock,
                                 {.routes = routes,
                                  .interface_address = {127, 0, 0, 1},
                                  .port = 0,
                                  .own_cids = {}},
                                 router, pool);
  ASSERT_TRUE(input.ok()) << input.status();
  EXPECT_EQ((*input)->joined(), 30u);
}

}  // namespace
}  // namespace wsc_server

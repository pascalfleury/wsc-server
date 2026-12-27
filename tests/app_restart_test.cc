// Restarts of the whole server in its process (D-40) with WSC clients
// connected over loopback.
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

#include "absl/cleanup/cleanup.h"
#include "absl/status/status.h"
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
#include "src/app/app.h"
#include "src/common/config_error.h"
#include "src/common/json_text.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"
#include "src/outputs/udp_sender.h"
#include "src/platform/ip_address.h"
#include "src/platform/net_interfaces.h"
#include "tests/ws_client.h"

namespace wsc_server {
namespace {

using ::testing::HasSubstr;

class AppRestartTest : public testing::Test {
 protected:
  void SetUp() override {
    // One per test: ctest runs them at the same time.
    const auto* info = testing::UnitTest::GetInstance()->current_test_info();
    dir_ = std::filesystem::path(testing::TempDir()) /
           (std::string("wsc_app_restart_") + info->name());
    std::filesystem::remove_all(dir_, ignored_);
  }
  void TearDown() override { std::filesystem::remove_all(dir_, ignored_); }

  std::filesystem::path dir_;
  std::error_code ignored_;
};

bool WaitForGeneration(const App& app, uint64_t n) {
  for (int i = 0; i < 1000 && app.generation() < n; ++i) {
    absl::SleepFor(absl::Milliseconds(10));
  }
  return app.generation() >= n;
}

TEST_F(AppRestartTest, RestartsWithSessionsOpen) {
  const auto app = App::Create(
      {.state_dir = dir_,
       .cfg_flags = {
           {"server",
            {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}}}});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  absl::Status result;
  std::thread runner([&] { result = (*app)->Run(stop.get_token()); });

  constexpr int kRestarts = 10;
  for (uint64_t generation = 1; generation <= kRestarts; ++generation) {
    ASSERT_TRUE(WaitForGeneration(**app, generation));
    const auto port = (*app)->info().Get("/server/port").value().get<int>();
    Client client(absl::StrCat("ws://127.0.0.1:", port, "/ws"));
    ASSERT_TRUE(client.WaitOpen());
    client.Send(Keepalive(static_cast<uint32_t>(generation)));
    ASSERT_TRUE(client.WaitReceived(1));  // a live session
    (*app)->RequestRestart();
    EXPECT_TRUE(client.WaitClosed());  // the restart ends it
  }
  ASSERT_TRUE(WaitForGeneration(**app, kRestarts + 1));
  stop.request_stop();
  runner.join();
  EXPECT_TRUE(result.ok()) << result;
}

// The change stream sends a node when its value differs: a node must read
// the same while nothing changes.
TEST_F(AppRestartTest, InfoReadsTheSameWhileNothingChanges) {
  const auto app = App::Create(
      {.state_dir = dir_,
       .cfg_flags = {
           {"server",
            {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}}}});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  absl::Status result;
  std::thread runner([&] { result = (*app)->Run(stop.get_token()); });
  ASSERT_TRUE(WaitForGeneration(**app, 1));
  const auto port = (*app)->info().Get("/server/port").value().get<int>();
  Client client(absl::StrCat("ws://127.0.0.1:", port, "/ws"));
  ASSERT_TRUE(client.WaitOpen());
  client.Send(Keepalive(1));
  ASSERT_TRUE(client.WaitReceived(1));

  const config::Json first = (*app)->info().Get("/sessions").value();
  absl::SleepFor(absl::Milliseconds(50));
  EXPECT_EQ((*app)->info().Get("/sessions").value(), first);
  EXPECT_EQ(first.size(), 1u);
  stop.request_stop();
  runner.join();
  EXPECT_TRUE(result.ok()) << result;
}

// The configured map at work: a cue arrives over WebSocket and leaves as an
// OSC message over UDP.
TEST_F(AppRestartTest, SendsACueAsTheMappedOscMessage) {
  asio::io_context io;
  asio::ip::udp::socket device(io, {asio::ip::make_address_v4("127.0.0.1"), 0});
  device.non_blocking(true);
  const uint16_t device_port = device.local_endpoint().port();
  const auto app = App::Create(
      {.state_dir = dir_,
       .cfg_flags = {
           {"server",
            {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}},
           {"outputs",
            {{"osc",
              {{"map", config::Json::array(
                           {{{"address", "lighting.cue.INDEX"},
                             {"message", "cue"},
                             {"path", "/eos/cue/{index}/fire"}}})}}}}}}});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  absl::Status result;
  std::thread runner([&] { result = (*app)->Run(stop.get_token()); });
  ASSERT_TRUE(WaitForGeneration(**app, 1));
  const auto port = (*app)->info().Get("/server/port").value().get<int>();
  Client client(absl::StrCat("ws://127.0.0.1:", port, "/ws"));
  ASSERT_TRUE(client.WaitOpen());

  const std::array<uint8_t, 6> to = {127,
                                     0,
                                     0,
                                     1,
                                     static_cast<uint8_t>(device_port >> 8),
                                     static_cast<uint8_t>(device_port & 0xFF)};
  constexpr std::array<uint8_t, 5> kCue42 = {0x01, 0x19, 0x80, 42, 0x00};
  client.Send(EncodeOrDie(
      {.header = {.flags = wsc::flags::kTransport | wsc::flags::kGateway,
                  .id = 1},
       .transport = wsc::TransportDescriptor{.protocol = wsc::Protocol::kOsc,
                                             .iface = wsc::Iface::kUdp,
                                             .addr_type = wsc::AddrType::kIpv4,
                                             .addr_data = to,
                                             .params = {}},
       .body = wsc::ControlCue{.address = kCue42,
                               .action = wsc::CueAction::kStart}}));

  std::array<char, 100> buffer{};
  size_t size = 0;
  for (int i = 0; i < 500 && size == 0; ++i) {
    asio::error_code ec;
    size = device.receive(asio::buffer(buffer), 0, ec);
    if (ec) {
      size = 0;
      absl::SleepFor(absl::Milliseconds(10));
    }
  }
  stop.request_stop();
  runner.join();
  EXPECT_TRUE(result.ok()) << result;
  EXPECT_EQ(std::string_view(buffer.data(), size),
            std::string_view("/eos/cue/42/fire\0\0\0\0,\0\0\0", 24));
}

// A stream follows a new rate from its next frame on, without a restart: at 10
// repeats a second, five frames take far less than the four seconds of the
// default. First the rate of the universe, then that of the output, once the
// universe has none of its own. With each comes partial_dmx, which shortens the
// repeats of channel 3 to three channels.
TEST_F(AppRestartTest, AppliesSettingsToARunningStream) {
  const auto app = App::Create(
      {.state_dir = dir_,
       .cfg_flags = {
           {"server",
            {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}}}});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  std::thread runner([&] { (*app)->Run(stop.get_token()).IgnoreError(); });
  const absl::Cleanup join = [&] {
    stop.request_stop();
    runner.join();
  };
  ASSERT_TRUE(WaitForGeneration(**app, 1));
  const auto port = (*app)->info().Get("/server/port").value().get<int>();
  Client client(absl::StrCat("ws://127.0.0.1:", port, "/ws"));
  ASSERT_TRUE(client.WaitOpen());

  asio::io_context io;
  const config::Json of_universe = {
      {"universes", {{"1", {{"min_rate_hz", 10}, {"partial_dmx", true}}}}}};
  const config::Json of_output = {{"universes", {{"1", nullptr}}},
                                  {"min_rate_hz", 10},
                                  {"partial_dmx", true}};
  for (const auto& [protocol, rate] :
       {std::pair(wsc::Protocol::kSacn, of_universe),
        std::pair(wsc::Protocol::kSacn, of_output),
        std::pair(wsc::Protocol::kArtNet, of_universe),
        std::pair(wsc::Protocol::kArtNet, of_output)}) {
    asio::ip::udp::socket device(io,
                                 {asio::ip::make_address_v4("127.0.0.1"), 0});
    device.non_blocking(true);
    const uint16_t to_port = device.local_endpoint().port();
    const std::array<uint8_t, 6> to = {127,
                                       0,
                                       0,
                                       1,
                                       static_cast<uint8_t>(to_port >> 8),
                                       static_cast<uint8_t>(to_port & 0xFF)};
    constexpr std::array<uint8_t, 1> kLevels = {255};
    client.Send(EncodeOrDie(
        {.header = {.flags = wsc::flags::kTransport | wsc::flags::kGateway,
                    .id = 1},
         .transport =
             wsc::TransportDescriptor{.protocol = protocol,
                                      .iface = wsc::Iface::kUdp,
                                      .addr_type = wsc::AddrType::kIpv4,
                                      .addr_data = to,
                                      .params = {}},
         .body = wsc::StreamChannels{
             .universe = 1, .start_channel = 3, .values = kLevels}}));
    std::array<char, 1024> buffer{};
    int frames = 0;
    size_t size = 0;
    const absl::Time end = absl::Now() + absl::Seconds(3);
    while (frames < 5 && absl::Now() < end) {
      asio::error_code ec;
      const size_t received = device.receive(asio::buffer(buffer), 0, ec);
      if (ec) {
        absl::SleepFor(absl::Milliseconds(5));
      } else {
        ++frames;
        size = received;
        if (frames == 1) {
          const std::string_view output =
              protocol == wsc::Protocol::kSacn ? "sacn" : "artnet";
          ASSERT_TRUE((*app)
                          ->store()
                          .Patch(absl::StrCat("/outputs/", output), rate)
                          .ok());
        }
      }
    }
    EXPECT_EQ(frames, 5) << static_cast<int>(protocol) << " " << rate;
    // The header; Art-Net sends an even number of channels.
    EXPECT_EQ(size, protocol == wsc::Protocol::kSacn ? 126u + 3u : 18u + 4u);
  }
  EXPECT_TRUE((*app)->store().PendingRestart().empty());
}

// The same for a parameter: by default its values may follow each other after
// 4 ms, at 2 a second the next one waits half a second.
TEST_F(AppRestartTest, AppliesARateToARunningParameter) {
  asio::io_context io;
  asio::ip::udp::socket device(io, {asio::ip::make_address_v4("127.0.0.1"), 0});
  const uint16_t to_port = device.local_endpoint().port();
  const auto app = App::Create(
      {.state_dir = dir_,
       .cfg_flags = {
           {"server",
            {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}}}});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  std::thread runner([&] { (*app)->Run(stop.get_token()).IgnoreError(); });
  const absl::Cleanup join = [&] {
    stop.request_stop();
    runner.join();
  };
  ASSERT_TRUE(WaitForGeneration(**app, 1));
  const auto port = (*app)->info().Get("/server/port").value().get<int>();
  Client client(absl::StrCat("ws://127.0.0.1:", port, "/ws"));
  ASSERT_TRUE(client.WaitOpen());

  const std::array<uint8_t, 6> to = {127,
                                     0,
                                     0,
                                     1,
                                     static_cast<uint8_t>(to_port >> 8),
                                     static_cast<uint8_t>(to_port & 0xFF)};
  constexpr std::array<uint8_t, 6> kLevel = {0x01, 0x10, 0x80, 2, 0x40, 0x00};
  // When the device has got it.
  const auto send = [&](uint8_t value) {
    const std::array<uint8_t, 1> values = {value};
    client.Send(EncodeOrDie(
        {.header = {.flags = wsc::flags::kTransport | wsc::flags::kGateway,
                    .id = value},
         .transport =
             wsc::TransportDescriptor{.protocol = wsc::Protocol::kOsc,
                                      .iface = wsc::Iface::kUdp,
                                      .addr_type = wsc::AddrType::kIpv4,
                                      .addr_data = to,
                                      .params = {}},
         .body = wsc::ControlParam{.address = kLevel,
                                   .type = wsc::ValueType::kU8,
                                   .value = values}}));
    std::array<char, 100> buffer{};
    size_t size = 0;
    device.async_receive(asio::buffer(buffer),
                         [&](const asio::error_code& /*ec*/, size_t received) {
                           size = received;
                         });
    io.restart();
    io.run_for(std::chrono::seconds(5));
    device.cancel();
    io.poll();
    EXPECT_GT(size, 0u);
    return absl::Now();
  };
  send(1);
  ASSERT_TRUE((*app)->store().Patch("/outputs/osc/max_rate_hz", 2).ok());
  const absl::Time second = send(2);
  EXPECT_GE(send(3) - second, absl::Milliseconds(400));
  EXPECT_TRUE((*app)->store().PendingRestart().empty());
}

// The way back: an OSC message arrives over UDP and reaches the client.
// Waits up to 5 s for a STATE_ANSWER whose JSON data `matches`, among those of
// `query_id`; null when none comes. (The computer's own devices also report.)
config::Json WaitForAnswer(Client& client, uint32_t query_id, auto matches) {
  for (size_t i = 0; client.WaitReceived(i + 1); ++i) {
    const wsc::Packet packet = client.Received(i);
    const auto* answer = std::get_if<wsc::StateAnswer>(&packet.body);
    if (answer == nullptr || answer->query_id != query_id) continue;
    config::Json data =
        config::ParseJson(std::string(answer->data.begin(), answer->data.end()))
            .value_or(config::Json());
    if (matches(data)) return data;
  }
  return {};
}

TEST_F(AppRestartTest, SendsAnOscMessageToTheClientAsFeedback) {
  asio::io_context io;
  asio::ip::udp::socket device(io, {asio::ip::make_address_v4("127.0.0.1"), 0});
  uint16_t input_port = 0;
  {
    const asio::ip::udp::socket free(io, {asio::ip::udp::v4(), 0});
    input_port = free.local_endpoint().port();
  }
  const auto app = App::Create(
      {.state_dir = dir_,
       .cfg_flags = {
           {"server",
            {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}},
           {"inputs", {{"osc", {{"port", input_port}}}}}}});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  absl::Status result;
  std::thread runner([&] { result = (*app)->Run(stop.get_token()); });
  ASSERT_TRUE(WaitForGeneration(**app, 1));
  const auto port = (*app)->info().Get("/server/port").value().get<int>();
  Client client(absl::StrCat("ws://127.0.0.1:", port, "/ws"));
  ASSERT_TRUE(client.WaitOpen());
  client.Send(Keepalive(1));  // starts the session
  ASSERT_TRUE(client.WaitReceived(1));

  constexpr std::string_view kMessage(
      "/audio/track/3/level\0\0\0\0,f\0\0\x3f\0\0\0", 32);
  asio::error_code ec;
  device.send_to(asio::buffer(kMessage),
                 {asio::ip::make_address_v4("127.0.0.1"), input_port}, 0, ec);
  EXPECT_FALSE(ec) << ec.message();
  EXPECT_EQ(WaitForAnswer(
                client, 0,
                [](const config::Json& data) { return data.contains("from"); }),
            config::Json::parse(
                R"({"address": "audio.track.3.level", "from": "127.0.0.1",
                    "source": "osc", "value": 0.5})"));
  stop.request_stop();
  runner.join();
  EXPECT_TRUE(result.ok()) << result;
}

// A network change reaches the outputs while they run: no console is
// disconnected, and changes waiting for a restart still wait (D-47).
TEST_F(AppRestartTest, AppliesANetworkChangeWhileItRuns) {
  std::atomic<bool> moved = false;
  const auto app = App::Create(
      {.state_dir = dir_,
       .cfg_flags =
           {{"server",
             {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}}},
       .interfaces = [&moved]() -> absl::StatusOr<std::vector<Ipv4Interface>> {
         // The sACN output sends from it: an address of this machine.
         return std::vector<Ipv4Interface>{
             {.name = "eth0",
              .address = {127, 0, 0, 1},
              .netmask = {255, 255, static_cast<uint8_t>(moved ? 0 : 255), 0}}};
       },
       .interfaces_check = absl::Milliseconds(20)});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  absl::Status result;
  std::thread runner([&] { result = (*app)->Run(stop.get_token()); });
  const absl::Cleanup join = [&] {
    stop.request_stop();
    runner.join();
  };
  ASSERT_TRUE(WaitForGeneration(**app, 1));
  const auto port = (*app)->info().Get("/server/port").value().get<int>();
  Client client(absl::StrCat("ws://127.0.0.1:", port, "/ws"));
  ASSERT_TRUE(client.WaitOpen());
  client.Send(Keepalive(1));
  ASSERT_TRUE(client.WaitReceived(1));
  ASSERT_TRUE((*app)->store().Patch("/server/max_event_streams", 7).ok());

  const auto broadcast = [&app] {
    return (*app)->info().Get("/artnet/broadcast").value();
  };
  EXPECT_EQ(broadcast(), config::Json::array({"127.0.0.255"}));
  moved = true;
  for (int i = 0; i < 200 && broadcast()[0] == "127.0.0.255"; ++i) {
    absl::SleepFor(absl::Milliseconds(10));
  }
  EXPECT_EQ(broadcast(), config::Json::array({"127.0.255.255"}));
  EXPECT_EQ((*app)->info().Get("/placement/networks").value()[0]["netmask"],
            "255.255.0.0");
  // One that the operator does not name is not used.
  ASSERT_TRUE((*app)
                  ->store()
                  .Patch("/server/interfaces", config::Json::array({"eth1"}))
                  .ok());
  for (int i = 0; i < 200 && !broadcast().empty(); ++i) {
    absl::SleepFor(absl::Milliseconds(10));
  }
  EXPECT_EQ(broadcast(), config::Json::array());
  EXPECT_EQ((*app)->info().Get("/interfaces").value(), config::Json::parse(R"([
      {"name": "eth0", "address": "127.0.0.1", "netmask": "255.255.0.0",
       "used": false},
      {"name": "eth1", "address": null, "netmask": null, "used": false}])"));
  EXPECT_EQ((*app)->generation(), 1u);
  client.Send(Keepalive(2));
  EXPECT_TRUE(client.WaitReceived(2));
  EXPECT_EQ((*app)->store().PendingRestart().size(), 1u);
}

// A limit counts from the next connection on; those there stay (D-48).
TEST_F(AppRestartTest, AppliesALimitWithoutARestart) {
  const auto app = App::Create(
      {.state_dir = dir_,
       .cfg_flags = {
           {"server",
            {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}}}});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  std::thread runner([&] { (*app)->Run(stop.get_token()).IgnoreError(); });
  const absl::Cleanup join = [&] {
    stop.request_stop();
    runner.join();
  };
  ASSERT_TRUE(WaitForGeneration(**app, 1));
  const auto port = (*app)->info().Get("/server/port").value().get<int>();
  const std::string url = absl::StrCat("ws://127.0.0.1:", port, "/ws");
  const auto answers = [](Client& client, uint8_t id) {
    client.Send(Keepalive(id));
    return client.WaitReceived(id);
  };
  Client first(url);
  ASSERT_TRUE(first.WaitOpen());
  ASSERT_TRUE(answers(first, 1));

  ASSERT_TRUE((*app)->store().Patch("/limits/connections", 1).ok());
  {
    Client second(url);
    EXPECT_TRUE(second.WaitClosed());
  }
  EXPECT_TRUE(answers(first, 2));

  ASSERT_TRUE((*app)->store().Patch("/limits/connections", 2).ok());
  Client third(url);
  ASSERT_TRUE(third.WaitOpen());
  EXPECT_TRUE(answers(third, 1));
  EXPECT_EQ((*app)->generation(), 1u);
  EXPECT_TRUE((*app)->store().PendingRestart().empty());
}

// F-02, on by default; switched off, it counts for open sessions too.
TEST_F(AppRestartTest, NamesItsIdInTheAnswerToAKeepalive) {
  const auto app = App::Create(
      {.state_dir = dir_,
       .cfg_flags = {
           {"server",
            {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}}}});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  std::thread runner([&] { (*app)->Run(stop.get_token()).IgnoreError(); });
  const absl::Cleanup join = [&] {
    stop.request_stop();
    runner.join();
  };
  ASSERT_TRUE(WaitForGeneration(**app, 1));
  const auto port = (*app)->info().Get("/server/port").value().get<int>();
  Client client(absl::StrCat("ws://127.0.0.1:", port, "/ws"));
  ASSERT_TRUE(client.WaitOpen());

  client.Send(Keepalive(1));
  ASSERT_TRUE(client.WaitReceived(1));
  const wsc::Packet named = client.Received(0);
  const auto& answer = std::get<wsc::StateAnswer>(named.body);
  EXPECT_EQ(answer.query_id, 1u);
  EXPECT_EQ(answer.format, wsc::AnswerFormat::kJson);
  EXPECT_EQ(
      config::Json::parse(answer.data.begin(), answer.data.end()),
      config::Json({{"server_id", (*app)->info().Get("/server/id").value()}}));

  ASSERT_TRUE((*app)->store().Patch("/server/keepalive_id", false).ok());
  client.Send(Keepalive(2));
  ASSERT_TRUE(client.WaitReceived(2));
  const wsc::Packet silent = client.Received(1);
  const auto& bare = std::get<wsc::StateAnswer>(silent.body);
  EXPECT_EQ(bare.status, wsc::AnswerStatus::kSuccess);
  EXPECT_EQ(bare.format, wsc::AnswerFormat::kRaw);
  EXPECT_TRUE(bare.data.empty());
  EXPECT_TRUE((*app)->store().PendingRestart().empty());
}

// Consoles on one universe, up to the limit (D-22).
TEST_F(AppRestartTest, LimitsTheSourcesOfAUniverse) {
  const auto app = App::Create(
      {.state_dir = dir_,
       .cfg_flags = {
           {"server",
            {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}}}});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  std::thread runner([&] { (*app)->Run(stop.get_token()).IgnoreError(); });
  const absl::Cleanup join = [&] {
    stop.request_stop();
    runner.join();
  };
  ASSERT_TRUE(WaitForGeneration(**app, 1));
  const auto port = (*app)->info().Get("/server/port").value().get<int>();
  const std::string url = absl::StrCat("ws://127.0.0.1:", port, "/ws");
  asio::io_context io;
  const asio::ip::udp::socket device(
      io, {asio::ip::make_address_v4("127.0.0.1"), 0});
  const uint16_t to_port = device.local_endpoint().port();
  const std::array<uint8_t, 6> to = {127,
                                     0,
                                     0,
                                     1,
                                     static_cast<uint8_t>(to_port >> 8),
                                     static_cast<uint8_t>(to_port & 0xFF)};
  for (const wsc::Protocol protocol :
       {wsc::Protocol::kSacn, wsc::Protocol::kArtNet}) {
    const auto send_level = [&](Client& client) {
      constexpr std::array<uint8_t, 1> kLevels = {255};
      client.Send(EncodeOrDie(
          {.header = {.flags = wsc::flags::kTransport | wsc::flags::kGateway,
                      .id = 1},
           .transport =
               wsc::TransportDescriptor{.protocol = protocol,
                                        .iface = wsc::Iface::kUdp,
                                        .addr_type = wsc::AddrType::kIpv4,
                                        .addr_data = to,
                                        .params = {}},
           .body = wsc::StreamChannels{
               .universe = 1, .start_channel = 1, .values = kLevels}}));
    };
    const auto refusal = [&](Client& client) -> std::string {
      if (!client.WaitReceived(1)) return "no answer";
      const wsc::Packet packet = client.Received(0);
      const auto* error = std::get_if<wsc::StateError>(&packet.body);
      return error == nullptr ? "no error" : std::string(error->message);
    };
    ASSERT_TRUE((*app)->store().Patch("/limits/universe_sources", 1).ok());
    Client first(url);
    ASSERT_TRUE(first.WaitOpen());
    send_level(first);
    first.Send(Keepalive(2));
    ASSERT_TRUE(first.WaitReceived(1));  // the level is on its way before it
    Client second(url);
    ASSERT_TRUE(second.WaitOpen());
    send_level(second);
    EXPECT_THAT(refusal(second), HasSubstr("already has 1 sources"));

    // At once, without a restart: now there is room for the second.
    ASSERT_TRUE((*app)->store().Patch("/limits/universe_sources", 2).ok());
    send_level(second);
    second.Send(Keepalive(2));
    ASSERT_TRUE(second.WaitReceived(2));
    Client third(url);
    ASSERT_TRUE(third.WaitOpen());
    send_level(third);
    EXPECT_THAT(refusal(third), HasSubstr("already has 2 sources"));
  }
  EXPECT_TRUE((*app)->store().PendingRestart().empty());
}

// Downstream discovery through the whole server (F-53, F-54): a source on the
// network shows up as feedback, in DISCOVER and in the info tree.
TEST_F(AppRestartTest, ListsAnSacnSourceEverywhere) {
  const auto loopback = []() -> absl::StatusOr<std::vector<Ipv4Interface>> {
    return std::vector<Ipv4Interface>{
        {.name = "lo", .address = {127, 0, 0, 1}, .netmask = {255, 0, 0, 0}}};
  };
  const auto app =
      App::Create({.state_dir = dir_,
                   .cfg_flags = {{"server",
                                  {{"port", 0},
                                   {"api_port", 0},
                                   {"bind_address", "127.0.0.1"}}}},
                   .interfaces = loopback});
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  absl::Status result;
  std::thread runner([&] { result = (*app)->Run(stop.get_token()); });
  const absl::Cleanup join = [&] {
    stop.request_stop();
    runner.join();
  };
  ASSERT_TRUE(WaitForGeneration(**app, 1));
  const auto port = (*app)->info().Get("/server/port").value().get<int>();
  Client client(absl::StrCat("ws://127.0.0.1:", port, "/ws"));
  ASSERT_TRUE(client.WaitOpen());
  client.Send(Keepalive(1));  // starts the session
  ASSERT_TRUE(client.WaitReceived(1));

  // 5568 is the port of all sACN on the computer: the CID is this test's own.
  const Uuid cid = Uuid::Parse("0d1f3a52-7c1e-4b8e-9d39-5a1f00c0ffee").value();
  std::array<uint8_t, e131::kMaxDiscoveryPacketSize> packet{};
  const size_t size =
      e131::EncodeDiscovery(
          {.cid = cid, .source_name = "Desk", .universes = {3}}, packet)
          .value();
  asio::io_context io;
  const std::vector<Ipv4Address> interfaces = {{127, 0, 0, 1}};
  const auto sender = UdpSender::Create(io, interfaces);
  ASSERT_TRUE(sender.ok()) << sender.status();
  ASSERT_TRUE(
      (*sender)
          ->Send({.address = e131::MulticastAddress(e131::kDiscoveryUniverse),
                  .port = e131::kPort},
                 std::span(packet).first(size))
          .ok());

  const auto is_ours = [&cid](const config::Json& entry) {
    return entry.is_object() && entry.value("id", "") == cid.ToString();
  };
  const config::Json change = WaitForAnswer(client, 0, is_ours);
  ASSERT_TRUE(change.is_object()) << "no feedback";
  EXPECT_EQ(change["source"], "sacn");
  const config::Json& entry = change["value"];
  EXPECT_EQ(entry["name"], "Desk");
  EXPECT_EQ(entry["address"]["ip"], "127.0.0.1");
  EXPECT_EQ(entry["details"]["universes"], config::Json::array({3}));

  const auto lists_it = [&entry](const config::Json& list) {
    return std::ranges::find(list, entry) != list.end();
  };
  client.Send(EncodeOrDie(
      {.header = {.flags = wsc::flags::kTransport | wsc::flags::kGateway,
                  .id = 7},
       .transport = wsc::TransportDescriptor{.protocol = wsc::Protocol::kSacn,
                                             .iface = wsc::Iface::kUdp,
                                             .addr_type = wsc::AddrType::kNone,
                                             .addr_data = {},
                                             .params = {}},
       .body = wsc::StateQuery{
           .type = wsc::QueryType::kDiscover, .target_id = "", .extra = {}}}));
  EXPECT_TRUE(WaitForAnswer(client, 7, lists_it).is_array());
  EXPECT_TRUE(lists_it((*app)->info().Get("/sacn/devices").value()));
}

// The channels 1-4 of sACN universe 7 move a machine: they belong to one
// console, and lock when it is lost (D-23).
class RangeLocksTest : public AppRestartTest {
 protected:
  static constexpr std::string_view kLocks = "/outputs/sacn/locks";

  // The server in `dir_`; stops when it goes.
  class Server {
   public:
    explicit Server(const std::filesystem::path& dir) {
      auto app = App::Create(
          {.state_dir = dir,
           .cfg_flags = {
               {"server",
                {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}},
               {"outputs",
                {{"sacn",
                  {{"ranges",
                    {{"7",
                      config::Json::array({{{"first", 1},
                                            {"last", 4},
                                            {"merge", "exclusive"},
                                            {"on_loss", "hold"}}})}}}}}}}}});
      if (!app.ok()) {
        ADD_FAILURE() << app.status();
        return;
      }
      app_ = *std::move(app);
      runner_ =
          std::thread([this] { app_->Run(stop_.get_token()).IgnoreError(); });
      EXPECT_TRUE(WaitForGeneration(*app_, 1));
    }
    ~Server() { Stop(); }
    void Stop() {
      stop_.request_stop();
      if (runner_.joinable()) runner_.join();
    }
    App& operator*() { return *app_; }
    App* operator->() { return app_.get(); }

    void Restart() {
      const uint64_t before = app_->generation();
      app_->RequestRestart();
      EXPECT_TRUE(WaitForGeneration(*app_, before + 1));
    }
    config::Json Locks() { return app_->state().Get(kLocks).value(); }
    config::Json WaitForLocks() {
      for (int i = 0; i < 500 && Locks().empty(); ++i) {
        absl::SleepFor(absl::Milliseconds(10));
      }
      return Locks();
    }
    std::string Url() {
      return absl::StrCat("ws://127.0.0.1:",
                          app_->info().Get("/server/port").value().get<int>(),
                          "/ws");
    }

   private:
    std::unique_ptr<App> app_;
    std::stop_source stop_;
    std::thread runner_;
  };

  RangeLocksTest() { receiver_.non_blocking(true); }

  // Sends channels 1-5 to the receiver and waits for a frame that has them on
  // channel 5, which any console may set. Returns its channels 1-5.
  std::vector<uint8_t> Play(Client& client,
                            const std::vector<uint8_t>& levels) {
    std::vector<uint8_t> to = {127, 0, 0, 1};
    const uint16_t port = receiver_.local_endpoint().port();
    to.push_back(static_cast<uint8_t>(port >> 8));
    to.push_back(static_cast<uint8_t>(port & 0xff));
    EXPECT_TRUE(client.WaitOpen());
    client.Send(EncodeOrDie(
        {.header = {.flags = wsc::flags::kTransport | wsc::flags::kGateway,
                    .id = 1},
         .transport =
             wsc::TransportDescriptor{.protocol = wsc::Protocol::kSacn,
                                      .iface = wsc::Iface::kUdp,
                                      .addr_type = wsc::AddrType::kIpv4,
                                      .addr_data = to,
                                      .params = {}},
         .body = wsc::StreamChannels{
             .universe = 7, .start_channel = 1, .values = levels}}));
    std::array<uint8_t, e131::kMaxPacketSize> buffer{};
    for (int i = 0; i < 500; ++i) {
      asio::error_code ec;
      const size_t n = receiver_.receive(asio::buffer(buffer), 0, ec);
      if (!ec && n == buffer.size()) {
        const auto channels = std::span(buffer).last(512).first(5);
        if (channels[4] == levels[4]) return {channels.begin(), channels.end()};
      }
      if (ec) absl::SleepFor(absl::Milliseconds(10));
    }
    return {};
  }
  // A console that sets the machine's channels and is lost.
  void LoseTheOwner(Server& server) {
    {
      Client owner(server.Url());
      EXPECT_EQ(Play(owner, {10, 20, 30, 40, 50}),
                (std::vector<uint8_t>{10, 20, 30, 40, 50}));
    }
    EXPECT_EQ(server.WaitForLocks().size(), 1u);
  }

  asio::io_context io_;
  asio::ip::udp::socket receiver_{io_,
                                  {asio::ip::make_address_v4("127.0.0.1"), 0}};
};

TEST_F(RangeLocksTest, StayUntilReleasedWhateverRestarts) {
  config::Json locks;
  {
    Server server(dir_);
    LoseTheOwner(server);
    locks = server.Locks();
    server.Restart();
    EXPECT_EQ(server.Locks(), locks);
    // The other console plays its lights; the machine stays where it was.
    Client other(server.Url());
    EXPECT_EQ(Play(other, {99, 99, 99, 99, 77}),
              (std::vector<uint8_t>{10, 20, 30, 40, 77}));
  }
  {
    Server server(dir_);  // the process starts again
    EXPECT_EQ(server.Locks(), locks);
    Client other(server.Url());
    EXPECT_EQ(Play(other, {99, 99, 99, 99, 78}),
              (std::vector<uint8_t>{10, 20, 30, 40, 78}));
    ASSERT_EQ(locks.size(), 1u);
    ASSERT_TRUE(
        server->state().Patch(kLocks, {{locks.begin().key(), nullptr}}).ok());
    EXPECT_TRUE(server.Locks().empty());
    EXPECT_EQ(Play(other, {99, 99, 99, 99, 79}),
              (std::vector<uint8_t>{99, 99, 99, 99, 79}));
    server.Stop();  // before `other` goes: a lost owner locks them again
  }
  Server server(dir_);
  EXPECT_TRUE(server.Locks().empty());
}

TEST_F(RangeLocksTest, TheStateSaysWhenItLastChanged) {
  Server server(dir_);
  const auto updated = [&server] {
    absl::Time time;
    std::string error;
    EXPECT_TRUE(absl::ParseTime(
        absl::RFC3339_full,
        server->state().Get("/last_updated").value().get<std::string>(), &time,
        &error))
        << error;
    return time;
  };
  const absl::Time started = updated();
  EXPECT_LT(absl::AbsDuration(absl::Now() - started), absl::Minutes(1));
  Client other(server.Url());
  {
    Client owner(server.Url());
    EXPECT_FALSE(Play(owner, {10, 20, 30, 40, 50}).empty());
    EXPECT_EQ(updated(), started);  // levels are no state
  }
  const config::Json locks = server.WaitForLocks();
  ASSERT_EQ(locks.size(), 1u);
  // The universe is held from then on too, a moment later.
  while (server->state().Get("/outputs/sacn/held").value().empty()) {
    absl::SleepFor(absl::Milliseconds(1));
  }
  const absl::Time locked = updated();
  EXPECT_GT(locked, started);
  EXPECT_FALSE(Play(other, {99, 99, 99, 99, 78}).empty());
  const absl::Time fed = updated();
  EXPECT_GT(fed, locked);  // no longer held
  ASSERT_TRUE(
      server->state().Patch(kLocks, {{locks.begin().key(), nullptr}}).ok());
  EXPECT_GT(updated(), fed);
}

// The server ends the sessions itself then: their consoles are not lost.
TEST_F(RangeLocksTest, ARestartLocksNothing) {
  Server server(dir_);
  Client owner(server.Url());
  EXPECT_FALSE(Play(owner, {10, 20, 30, 40, 50}).empty());
  server.Restart();
  absl::SleepFor(absl::Milliseconds(100));
  EXPECT_TRUE(server.Locks().empty());
}

}  // namespace
}  // namespace wsc_server

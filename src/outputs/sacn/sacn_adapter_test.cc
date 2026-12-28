#include "src/outputs/sacn/sacn_adapter.h"

#include <array>
#include <cstdint>
#include <future>
#include <memory>
#include <span>
#include <thread>
#include <variant>
#include <vector>

#include "absl/time/time.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/testing/fake_clock.h"
#include "libwsc_server/testing/fake_reply_sink.h"
#include "src/core/uuid.h"
#include "src/metrics/metrics.h"
#include "src/outputs/network_interfaces.h"
#include "src/platform/net_interfaces.h"
#include "src/routing/message.h"
#include "src/routing/output_adapter.h"
#include "testing/fake_datagram_sender.h"

namespace wsc_server {
namespace {

constexpr std::array<uint8_t, 6> kUnicast = {10, 0, 0, 7, 0x15, 0xC0};

Message ChannelsMessage(std::span<const uint8_t> values) {
  Message message;
  message.frame = std::make_shared<Frame>(1);
  message.packet.header.id = 1;
  message.packet.header.flags = wsc::flags::kTransport | wsc::flags::kGateway;
  message.packet.body =
      wsc::StreamChannels{.universe = 1, .start_channel = 1, .values = values};
  message.packet.transport =
      wsc::TransportDescriptor{.protocol = wsc::Protocol::kSacn,
                               .iface = wsc::Iface::kUdp,
                               .addr_type = wsc::AddrType::kIpv4,
                               .addr_data = kUnicast,
                               .params = {}};
  return message;
}

TEST(SacnAdapterTest, SendsOnTheStrandAndCoalescesBurstUpdates) {
  asio::io_context io;
  FakeClock clock;
  FakeDatagramSender sender;
  const Uuid server_id =
      Uuid::Parse("35797cde-3def-48f8-bb5a-19713477591e").value();
  Metrics metrics;
  SacnAdapter adapter(io.get_executor(), clock,
                      {.cid = SacnCid(server_id, "main")}, sender, metrics);
  EXPECT_EQ(adapter.protocols().front(), wsc::Protocol::kSacn);

  const std::vector<uint8_t> a(4, 1);
  const std::vector<uint8_t> b(4, 2);
  adapter.Submit(ChannelsMessage(a));
  EXPECT_TRUE(sender.sent.empty());  // posted, not run inline
  io.poll();
  ASSERT_EQ(sender.sent.size(), 1u);

  // Same instant on the clock: within the 44 Hz interval, so b waits for the
  // timer instead of going out at once.
  adapter.Submit(ChannelsMessage(b));
  io.poll();
  EXPECT_EQ(sender.sent.size(), 1u);
}

TEST(SacnAdapterTest, ReportsEachResultToTheSender) {
  asio::io_context io;
  FakeClock clock;
  FakeDatagramSender sender;
  const Uuid cid = Uuid::Parse("35797cde-3def-48f8-bb5a-19713477591e").value();
  Metrics metrics;
  SacnAdapter adapter(io.get_executor(), clock, {.cid = cid}, sender, metrics);
  const auto sink = std::make_shared<FakeReplySink>();
  const std::vector<uint8_t> values(4, 1);

  Message accepted = ChannelsMessage(values);
  accepted.packet.header.id = 5;
  accepted.reply = sink;
  Message rejected = ChannelsMessage(values);
  rejected.packet.header.id = 6;
  std::get<wsc::StreamChannels>(rejected.packet.body).universe = 0;
  rejected.reply = sink;
  adapter.Submit(accepted);
  adapter.Submit(rejected);
  io.poll();

  ASSERT_EQ(sink->results.size(), 2u);
  EXPECT_EQ(sink->results[0].id, 5u);
  EXPECT_TRUE(sink->results[0].status.ok());
  EXPECT_EQ(sink->results[1].id, 6u);
  EXPECT_EQ(wsc::GetErrorCode(sink->results[1].status),
            wsc::ErrorCode::kValidationFailed);
  EXPECT_EQ(metrics.At({"outputs", "sacn", "applied"}).value(), 1u);
  EXPECT_EQ(metrics.At({"outputs", "sacn", "rejected"}).value(), 1u);
  // The accepted packet's stream, under its destination and universe.
  uint64_t sent = 0;
  for (const Metrics::Sample& sample : metrics.Read()) {
    if (sample.path.size() == 6 && sample.path[2] == "streams" &&
        sample.path[5] == "sent") {
      sent += sample.since_start;
    }
  }
  EXPECT_EQ(sent, 1u);
}

TEST(SacnAdapterTest, PlacesByItsSwitchAndItsNetworks) {
  asio::io_context io;
  FakeClock clock;
  FakeDatagramSender sender;
  Metrics metrics;
  const Uuid cid = Uuid::Parse("35797cde-3def-48f8-bb5a-19713477591e").value();
  const std::vector<uint8_t> values(4, 1);
  const Message message = ChannelsMessage(values);
  const auto place = [&](SacnAdapter::Options options) {
    return SacnAdapter(io.get_executor(), clock, {.cid = cid}, sender, metrics,
                       options)
        .Place(message.packet);
  };
  Ipv4Interface iface = {
      .name = "eth0", .address = {172, 16, 0, 1}, .netmask = {255, 255, 0, 0}};
  NetworkInterfaces network(
      [&iface] { return std::vector<Ipv4Interface>{iface}; });
  EXPECT_EQ(place({}), Placement::kHere);
  EXPECT_EQ(place({.enabled = false}), Placement::kOff);
  EXPECT_EQ(place({.networks = &network}), Placement::kHere);  // not known
  network.Refresh({});
  EXPECT_EQ(place({.networks = &network}), Placement::kBetterElsewhere);
  iface = {.name = "eth0",
           .address = {kUnicast[0], kUnicast[1], kUnicast[2], 1},
           .netmask = {255, 255, 255, 0}};
  network.Refresh({});
  EXPECT_EQ(place({.networks = &network}), Placement::kHere);
}

TEST(SacnAdapterTest, RejectedPacketsSendNothing) {
  asio::io_context io;
  FakeClock clock;
  FakeDatagramSender sender;
  const Uuid cid = Uuid::Parse("35797cde-3def-48f8-bb5a-19713477591e").value();
  Metrics metrics;
  SacnAdapter adapter(io.get_executor(), clock, {.cid = cid}, sender, metrics);
  const std::vector<uint8_t> values(4, 1);
  Message message = ChannelsMessage(values);
  std::get<wsc::StreamChannels>(message.packet.body).universe = 0;
  adapter.Submit(message);
  io.poll();
  EXPECT_TRUE(sender.sent.empty());
}

TEST(SacnAdapterTest, SubmitsFromManyThreadsAreSerialisedOnTheStrand) {
  // Run under the tsan preset: concurrent Submit() calls must only reach the
  // streams through the adapter's strand.
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  const SystemClock clock;
  FakeDatagramSender sender;
  const Uuid cid = Uuid::Parse("35797cde-3def-48f8-bb5a-19713477591e").value();
  Metrics metrics;
  SacnAdapter adapter(io.get_executor(), clock, {.cid = cid}, sender, metrics);

  std::vector<std::thread> runners;
  runners.reserve(4);
  for (int i = 0; i < 4; ++i) runners.emplace_back([&io] { io.run(); });
  const std::vector<uint8_t> values(4, 1);
  {
    std::vector<std::jthread> producers;
    producers.reserve(4);
    for (int p = 0; p < 4; ++p) {
      producers.emplace_back([&adapter, &values] {
        for (int n = 0; n < 500; ++n) adapter.Submit(ChannelsMessage(values));
      });
    }
  }
  // Let the posted work finish, then stop the runners. On the strand, as the
  // work is: elsewhere a free runner could be done before it.
  std::promise<void> drained;
  adapter.Post([&drained](auto&, absl::Time) { drained.set_value(); });
  drained.get_future().wait();
  work.reset();
  io.stop();
  for (std::thread& t : runners) t.join();
  EXPECT_FALSE(sender.sent.empty());  // the first update went out at once
}

}  // namespace
}  // namespace wsc_server

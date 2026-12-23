// The discovery of sACN sources over loopback (CODING.org: real sockets only
// in tests/).
#include "src/outputs/sacn/sacn_discovery.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

#include "absl/status/statusor.h"
#include "gtest/gtest.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"
#include "src/outputs/device_table.h"
#include "src/outputs/udp_sender.h"
#include "src/platform/ip_address.h"

namespace wsc_server {
namespace {

TEST(SacnDiscoveryTest, ListsASourceThatAnnouncesItsUniverses) {
  asio::io_context io;
  const SystemClock clock;
  const Uuid own = Uuid::FromBytes({1});
  DeviceTable table("sacn", {}, nullptr);
  const std::vector<Ipv4Address> loopback = {{127, 0, 0, 1}};
  auto discovery = SacnDiscovery::Create(
      io.get_executor(), clock,
      {.interfaces = std::vector<Ipv4Address>{}, .port = 0, .own_cid = own},
      table);
  ASSERT_TRUE(discovery.ok()) << discovery.status();
  (*discovery)->Start();
  io.run_for(std::chrono::milliseconds(10));  // receives
  (*discovery)->SetInterfaces(loopback);      // the interface comes
  io.run_for(std::chrono::milliseconds(10));

  auto sender = UdpSender::Create(io, loopback);
  ASSERT_TRUE(sender.ok()) << sender.status();
  // The server's own announcement first: it is left out.
  for (const Uuid& cid : {own, Uuid::FromBytes({})}) {
    std::array<uint8_t, e131::kMaxDiscoveryPacketSize> packet{};
    const size_t size =
        e131::EncodeDiscovery({.cid = cid,
                               .source_name = cid == own ? "own" : "Desk",
                               .universes = {3}},
                              packet)
            .value();
    ASSERT_TRUE(
        (*sender)
            ->Send({.address = e131::MulticastAddress(e131::kDiscoveryUniverse),
                    .port = (*discovery)->port()},
                   std::span(packet).first(size))
            .ok());
  }
  const auto give_up =
      std::chrono::steady_clock::now() + std::chrono::seconds(5);
  while (table.Entries().empty() &&
         std::chrono::steady_clock::now() < give_up) {
    io.run_for(std::chrono::milliseconds(10));
  }
  ASSERT_EQ(table.Entries().size(), 1u);
  EXPECT_EQ(table.Entries()[0]["name"], "Desk");
  io.stop();
}

}  // namespace
}  // namespace wsc_server

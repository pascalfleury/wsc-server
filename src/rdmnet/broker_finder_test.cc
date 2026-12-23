#include "src/rdmnet/broker_finder.h"

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc_server/asio.h"

namespace wsc_server::rdmnet {
namespace {

using ::testing::Optional;

MdnsService Service(const std::string& name, const std::string& scope) {
  return {.key = {.type = "_rdmnet._tcp", .name = name},
          .host = name + ".local",
          .port = 8888,
          .txt = {{"TxtVers", "1"}, {"E133Scope", scope}}};
}

TEST(BrokerFinderTest, ChoosesTheBrokerOfTheScope) {
  const std::vector<MdnsService> services = {Service("a", "stage"),
                                             Service("b", "default")};
  EXPECT_THAT(ChooseBroker(services, "default", std::nullopt),
              Optional(BrokerHost{.host = "b.local", .port = 8888}));
  EXPECT_EQ(ChooseBroker(services, "other", std::nullopt), std::nullopt);
}

TEST(BrokerFinderTest, StaysWithTheBrokerItHas) {
  const std::vector<MdnsService> services = {Service("a", "default"),
                                             Service("b", "default")};
  const BrokerHost b = {.host = "b.local", .port = 8888};
  EXPECT_THAT(ChooseBroker(services, "default", b), Optional(b));
  EXPECT_THAT(
      ChooseBroker(services, "default", BrokerHost{.host = "c", .port = 1}),
      Optional(BrokerHost{.host = "a.local", .port = 8888}));
}

TEST(BrokerFinderTest, AsksTheSystemForTheAddressOfAHost) {
  asio::io_context io;
  std::optional<BrokerAddress> found;
  const BrokerFinder finder(
      asio::make_strand(io.get_executor()), "default",
      BrokerHost{.host = "127.0.0.1", .port = 8888}, 64, {},
      [&found](const BrokerAddress& address) { found = address; });
  io.run();
  EXPECT_THAT(found,
              Optional(BrokerAddress{.ip = {127, 0, 0, 1}, .port = 8888}));
}

// The library reports each of its own failed attempts; were each to start the
// time again, the name would never be looked up.
TEST(BrokerFinderTest, LooksUpAgainHoweverOftenItIsAsked) {
  asio::io_context io;
  int lookups = 0;
  std::unique_ptr<BrokerFinder> finder;
  finder = std::make_unique<BrokerFinder>(
      asio::make_strand(io.get_executor()), "default",
      BrokerHost{.host = "broker", .port = 8888}, 64,
      BrokerLookup{
          .retry = absl::Milliseconds(50),
          .resolve =
              [&lookups](const BrokerHost&, const BrokerLookup::Done& done) {
                ++lookups;
                done(BrokerAddress{});
              }},
      [](const BrokerAddress&) {});
  const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (lookups < 3 && std::chrono::steady_clock::now() < end) {
    finder->Again();
    io.restart();
    io.run_for(std::chrono::milliseconds(5));
  }
  EXPECT_GE(lookups, 3);
}

}  // namespace
}  // namespace wsc_server::rdmnet

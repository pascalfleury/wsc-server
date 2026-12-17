#include "src/rdmnet/broker_finder.h"

#include <optional>
#include <string>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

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

TEST(BrokerFinderTest, ReadsAHostAndPort) {
  const auto broker = ParseBrokerHost("desk.local:8888");
  ASSERT_TRUE(broker.ok());
  EXPECT_EQ(*broker, (BrokerHost{.host = "desk.local", .port = 8888}));
  for (const char* text : {"", "desk.local", ":8888", "desk:0", "desk:99999"}) {
    EXPECT_FALSE(ParseBrokerHost(text).ok()) << text;
  }
}

}  // namespace
}  // namespace wsc_server::rdmnet

#include "src/common/host_port.h"

#include <string_view>

#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;

TEST(HostPortTest, ParsesIpv4Ipv6AndNames) {
  EXPECT_EQ(*ParseHostPort("10.0.0.5:8888"),
            (HostPort{.host = "10.0.0.5", .port = 8888}));
  EXPECT_EQ(*ParseHostPort("[fe80::1]:4516"),
            (HostPort{.host = "fe80::1", .port = 4516}));
  EXPECT_EQ(*ParseHostPort("[::ffff:10.0.0.5]:1"),
            (HostPort{.host = "::ffff:10.0.0.5", .port = 1}));
  EXPECT_EQ(*ParseHostPort("desk.local:65535"),
            (HostPort{.host = "desk.local", .port = 65535}));
  EXPECT_EQ(*ParseHostPort("desk.local.:4516"),
            (HostPort{.host = "desk.local.", .port = 4516}));
  EXPECT_EQ(*ParseHostPort("rack-2:80"),
            (HostPort{.host = "rack-2", .port = 80}));
  EXPECT_EQ(*ParseHostPort("[fe80::1%eth0]:80"),
            (HostPort{.host = "fe80::1%eth0", .port = 80}));
}

TEST(HostPortTest, RefusesWhatNoSocketReaches) {
  for (const std::string_view text :
       {"",          "desk",           ":8888",
        "desk:",     "desk:0",         "desk:65536",
        "desk:x",    "fe80::1:4516",   "[fe80::1:4516",
        "[desk]:80", "[10.0.0.5]:80",  "10.0.0.256:80",
        "10.0.0:80", "-desk:80",       "desk-:80",
        "de sk:80",  "desk..local:80", ".:80",
        "desk..:80", "a/b:80",         "10.0.0.5:80:80"}) {
    EXPECT_FALSE(ParseHostPort(text).ok()) << text;
  }
}

TEST(HostPortTest, UrlHostBracketsIpv6Only) {
  EXPECT_EQ(UrlHost("fe80::1"), "[fe80::1]");
  EXPECT_EQ(UrlHost("10.0.0.5"), "10.0.0.5");
  EXPECT_EQ(UrlHost("desk.local"), "desk.local");
}

TEST(HostPortTest, ReadsAnIpv4AddressWithAnOptionalPort) {
  EXPECT_THAT(*ParseIpv4AddrData("10.0.0.7", 5568),
              ElementsAre(10, 0, 0, 7, 0x15, 0xC0));
  EXPECT_THAT(*ParseIpv4AddrData("127.0.0.1:6000", 5568),
              ElementsAre(127, 0, 0, 1, 0x17, 0x70));
}

TEST(HostPortTest, RefusesOtherIpv4Endpoints) {
  for (const char* bad :
       {"", "10.0.0", "10.0.0.256", "10.0.0.1:", "10.0.0.1:70000", "a:b:c"}) {
    EXPECT_FALSE(ParseIpv4AddrData(bad, 5568).ok()) << bad;
  }
}

}  // namespace
}  // namespace wsc_server

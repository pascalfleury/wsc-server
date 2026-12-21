#include "src/common/host_port.h"

#include <array>
#include <cstdint>
#include <string_view>

#include "absl/status/statusor.h"
#include "gtest/gtest.h"

namespace wsc_server {
namespace {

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

TEST(HostPortTest, DottedRoundTrips) {
  constexpr std::array<uint8_t, 4> kAddress = {192, 168, 1, 255};
  EXPECT_EQ(Dotted(kAddress), "192.168.1.255");
  EXPECT_EQ(ParseDotted("192.168.1.255"), kAddress);
  for (const std::string_view text :
       {"", "192.168.1", "192.168.1.256", "192.168.1.1:80", "::1", "desk"}) {
    EXPECT_FALSE(ParseDotted(text).has_value()) << text;
  }
}

}  // namespace
}  // namespace wsc_server

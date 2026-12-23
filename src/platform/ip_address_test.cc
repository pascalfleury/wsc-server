#include "src/platform/ip_address.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string_view>

#include "absl/strings/str_cat.h"
#include "gtest/gtest.h"

namespace wsc_server {
namespace {

constexpr std::array<uint8_t, 16> kLinkLocal = {0xfe, 0x80, 0, 0, 0, 0, 0, 0,
                                                0,    0,    0, 0, 0, 0, 0, 1};

TEST(IpAddressTest, ReadsWholeAddressesOnly) {
  EXPECT_EQ(ParseIpv4("10.0.0.5"), (Ipv4Address{10, 0, 0, 5}));
  EXPECT_EQ(ParseIpv6("fe80::1"), kLinkLocal);
  for (const std::string_view text :
       {"", "10", "10.0.1", "10.0.0.256", "10.0.0.5:80", "[fe80::1]",
        "[fe80::1]:80", "desk"}) {
    EXPECT_EQ(ParseIpv4(text), std::nullopt) << text;
    EXPECT_EQ(ParseIpv6(text), std::nullopt) << text;
  }
}

TEST(IpAddressTest, LeavesOutTheZone) {
  EXPECT_EQ(ParseIpv6("fe80::1%eth0"), kLinkLocal);
  EXPECT_EQ(ParseIpv6("fe80::1%"), std::nullopt);
  EXPECT_EQ(ParseIpv6("%eth0"), std::nullopt);
  EXPECT_EQ(ParseIpv4("10.0.0.5%eth0"), std::nullopt);
}

TEST(IpAddressTest, WritesAnIpv4AddressWithDots) {
  EXPECT_EQ(absl::StrCat(Ipv4Address{192, 168, 1, 255}), "192.168.1.255");
}

}  // namespace
}  // namespace wsc_server

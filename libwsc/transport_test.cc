#include "libwsc/transport.h"

#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc {
namespace {

using ::testing::ElementsAre;

TEST(ParseIpv4AddrDataTest, ReadsAddressAndOptionalPort) {
  EXPECT_THAT(*ParseIpv4AddrData("10.0.0.7", 5568),
              ElementsAre(10, 0, 0, 7, 0x15, 0xC0));
  EXPECT_THAT(*ParseIpv4AddrData("127.0.0.1:6000", 5568),
              ElementsAre(127, 0, 0, 1, 0x17, 0x70));
}

TEST(ParseIpv4AddrDataTest, RejectsMalformedEndpoints) {
  for (const char* bad :
       {"", "10.0.0", "10.0.0.256", "10.0.0.1:", "10.0.0.1:70000", "a:b:c"}) {
    EXPECT_FALSE(ParseIpv4AddrData(bad, 5568).ok()) << bad;
  }
}

}  // namespace
}  // namespace wsc

// What dns_sd_operation.cc sets up in Avahi's library.
#include <avahi-common/malloc.h>

#include <cstddef>
#include <cstring>
#include <span>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/discovery/mdns_browser.h"

namespace wsc_server {
namespace {

constexpr size_t kSize = 200;  // about a DNSServiceRef

TEST(AvahiMemoryTest, IsZeroWhereOtherDataWasBefore) {
  // Deleting nothing links the library's dns_sd.h code into this test.
  MdnsBrowseDeleter()(nullptr);
  void* used = avahi_malloc(kSize);
  ASSERT_NE(used, nullptr);
  std::memset(used, 0xbe, kSize);
  avahi_free(used);
  // malloc gives out the block freed last again.
  auto* const again = static_cast<unsigned char*>(avahi_malloc(kSize));
  ASSERT_NE(again, nullptr);
  EXPECT_THAT(std::span(again, kSize), testing::Each(0));
  avahi_free(again);
}

}  // namespace
}  // namespace wsc_server

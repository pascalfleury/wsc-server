#include "src/outputs/sacn/sacn_sources.h"

#include <array>
#include <cstdint>
#include <string>
#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/common/config_error.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"
#include "src/outputs/device_table.h"
#include "src/platform/ip_address.h"

namespace wsc_server {
namespace {

using config::Json;

const absl::Time kStart = absl::FromUnixSeconds(1000);
constexpr Ipv4Address kIp = {10, 0, 0, 7};
constexpr Ipv4Address kOtherIp = {192, 168, 1, 7};

e131::DiscoveryPacket Page(uint8_t page, uint8_t last,
                           std::vector<uint16_t> universes,
                           uint8_t source = 1) {
  std::array<uint8_t, 16> cid{};
  cid.back() = source;
  return {.cid = Uuid::FromBytes(cid),
          .source_name = "Desk",
          .page = page,
          .last_page = last,
          .universes = std::move(universes)};
}

class SacnSourcesTest : public ::testing::Test {
 protected:
  [[nodiscard]] Json Universes() const {
    return table_.Entries().at(0)["details"]["universes"];
  }

  int changes_ = 0;
  DeviceTable table_{"sacn", {}, [this](auto, const Json&) { ++changes_; }};
  SacnSources sources_{2, table_};
};

TEST_F(SacnSourcesTest, ListsASourceUntilItFallsSilent) {
  EXPECT_EQ(sources_.Tick(kStart), absl::InfiniteFuture());
  sources_.OnPacket(Page(0, 0, {7, 1}), kIp, kStart);
  EXPECT_EQ(table_.Entries(), Json::parse(R"([{
      "protocol": "sacn", "id": "00000000-0000-0000-0000-000000000001",
      "name": "Desk", "address": {"ip": "10.0.0.7"},
      "details": {"universes": [1, 7]}}])"));
  // The same again, also from its other network: no change.
  sources_.OnPacket(Page(0, 0, {7, 1}), kOtherIp, kStart + absl::Seconds(10));
  EXPECT_EQ(changes_, 1);

  const absl::Time end = kStart + absl::Seconds(10) + SacnSources::kTimeout;
  EXPECT_EQ(sources_.Tick(end - absl::Seconds(1)), end);
  EXPECT_EQ(table_.Entries().size(), 1u);
  EXPECT_EQ(sources_.Tick(end), absl::InfiniteFuture());
  EXPECT_EQ(table_.Entries().size(), 0u);
}

TEST_F(SacnSourcesTest, WaitsForAllPages) {
  sources_.OnPacket(Page(1, 1, {600}), kIp, kStart);
  EXPECT_EQ(table_.Entries().size(), 0u);
  sources_.OnPacket(Page(0, 1, {1, 2}), kIp, kStart);
  EXPECT_EQ(Universes(), Json({1, 2, 600}));
  // It sends fewer now.
  sources_.OnPacket(Page(0, 0, {2}), kIp, kStart);
  EXPECT_EQ(Universes(), Json::array({2}));
  // A page past the last one is nonsense.
  sources_.OnPacket(Page(3, 0, {9}), kIp, kStart);
  EXPECT_EQ(Universes(), Json::array({2}));
}

TEST_F(SacnSourcesTest, BoundsPagesAndSources) {
  for (int page = 0; page < 256; ++page) {
    sources_.OnPacket(Page(static_cast<uint8_t>(page), 255,
                           {static_cast<uint16_t>(page + 1)}),
                      kIp, kStart);
  }
  EXPECT_EQ(Universes(), Json({1, 2, 3, 4}));
  EXPECT_EQ(table_.Entries().at(0)["details"]["more_universes"], true);

  sources_.OnPacket(Page(0, 0, {1}, 2), kIp, kStart);
  sources_.OnPacket(Page(0, 0, {1}, 3), kIp, kStart);
  EXPECT_EQ(table_.Entries().size(), 2u);
  // There is room again once the others are silent.
  sources_.OnPacket(Page(0, 0, {1}, 3), kIp, kStart + SacnSources::kTimeout);
  EXPECT_EQ(table_.Entries().size(), 1u);
}

}  // namespace
}  // namespace wsc_server

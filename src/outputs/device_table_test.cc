#include "src/outputs/device_table.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/common/json_text.h"

namespace wsc_server {
namespace {

using config::Json;
using ::testing::ElementsAre;
using ::testing::IsEmpty;
using ::testing::Pair;

wsc::Packet Query(wsc::QueryType type,
                  wsc::AddrType addr_type = wsc::AddrType::kNone,
                  std::span<const uint8_t> address = {}) {
  wsc::Packet packet;
  packet.body = wsc::StateQuery{.type = type, .target_id = "", .extra = {}};
  packet.transport.emplace();
  packet.transport->addr_type = addr_type;
  packet.transport->addr_data = address;
  return packet;
}

Json ListOf(const QueryAnswer& answer) {
  return config::ParseJson(std::string(answer.data.begin(), answer.data.end()))
      .value_or(Json());
}

std::vector<std::string> Ids(const absl::StatusOr<QueryAnswer>& answer) {
  std::vector<std::string> ids;
  if (!answer.ok()) return {std::string(answer.status().message())};
  for (const Json& entry : ListOf(*answer)) ids.push_back(entry["id"]);
  return ids;
}

class DeviceTableTest : public ::testing::Test {
 protected:
  std::vector<std::pair<std::string, Json>> changes_;
  DeviceTable table_{
      "artnet",
      {wsc::AddrType::kIpv4, wsc::AddrType::kUsb, wsc::AddrType::kSerial},
      [this](std::string_view id, const Json& entry) {
        changes_.emplace_back(id, entry);
      }};
};

TEST_F(DeviceTableTest, TellsEachChangeOnce) {
  const Json entry = Json::parse(R"({"protocol": "artnet", "id": "a",
      "name": "Dimmer", "address": {"ip": "10.0.0.9"},
      "details": {"ports": 2}})");
  table_.Put({.id = "a",
              .name = "Dimmer",
              .address = {{"ip", "10.0.0.9"}},
              .details = {{"ports", 2}}});
  table_.Put({.id = "a",
              .name = "Dimmer",
              .address = {{"ip", "10.0.0.9"}},
              .details = {{"ports", 2}}});
  EXPECT_THAT(changes_, ElementsAre(Pair("a", entry)));
  EXPECT_EQ(table_.Entries(), Json::array({entry}));

  changes_.clear();
  table_.Remove("a");
  table_.Remove("a");
  EXPECT_THAT(changes_, ElementsAre(Pair("a", Json())));
  EXPECT_EQ(table_.Entries(), Json::array());
}

TEST_F(DeviceTableTest, ReplaceTellsOnlyWhatDiffers) {
  const DeviceTable::Device a = {
      .id = "a", .name = "", .address = Json::object(), .details = {}};
  DeviceTable::Device b = a;
  b.id = "b";
  DeviceTable::Device c = a;
  c.id = "c";
  table_.Replace({a, b});
  changes_.clear();
  table_.Replace({b, c});
  ASSERT_EQ(changes_.size(), 2u);
  EXPECT_THAT(changes_[0], Pair("a", Json()));
  EXPECT_EQ(changes_[1].first, "c");
  // Nothing known: no key.
  EXPECT_FALSE(changes_[1].second.contains("name"));
  EXPECT_FALSE(changes_[1].second.contains("details"));
}

TEST_F(DeviceTableTest, ReplacesTextThatIsNotUtf8) {
  table_.Put({.id = "caf\xE9",
              .name = "caf\xE9",
              .address = Json::object(),
              .details = {}});
  ASSERT_EQ(changes_.size(), 1u);
  EXPECT_EQ(changes_[0].first, "caf\xEF\xBF\xBD");
  EXPECT_EQ(changes_[0].second["name"], "caf\xEF\xBF\xBD");
  table_.Remove("caf\xE9");
  EXPECT_THAT(changes_[1], Pair("caf\xEF\xBF\xBD", Json()));
}

TEST_F(DeviceTableTest, TheAddressNarrowsTheList) {
  table_.Put({.id = "net",
              .name = "",
              .address = {{"ip", "10.0.0.9"}},
              .details = {}});
  table_.Put({.id = "usb",
              .name = "",
              .address = {{"usb", "0403:6001"}, {"port_index", {0, 3}}},
              .details = {}});
  const auto discover = wsc::QueryType::kDiscover;
  EXPECT_THAT(Ids(table_.Answer(Query(discover))), ElementsAre("net", "usb"));
  constexpr std::array<uint8_t, 6> kIp = {10, 0, 0, 9, 0x19, 0x36};
  EXPECT_THAT(Ids(table_.Answer(Query(discover, wsc::AddrType::kIpv4, kIp))),
              ElementsAre("net"));
  constexpr std::array<uint8_t, 4> kUsb = {0x04, 0x03, 0x60, 0x01};
  EXPECT_THAT(Ids(table_.Answer(Query(discover, wsc::AddrType::kUsb, kUsb))),
              ElementsAre("usb"));
  constexpr std::array<uint8_t, 1> kPort3 = {3};
  constexpr std::array<uint8_t, 1> kPort1 = {1};
  EXPECT_THAT(
      Ids(table_.Answer(Query(discover, wsc::AddrType::kSerial, kPort3))),
      ElementsAre("usb"));
  EXPECT_THAT(
      Ids(table_.Answer(Query(discover, wsc::AddrType::kSerial, kPort1))),
      IsEmpty());

  const DeviceTable plain("osc", {}, nullptr);
  EXPECT_EQ(
      wsc::GetErrorCode(
          plain.Answer(Query(discover, wsc::AddrType::kIpv4, kIp)).status()),
      wsc::ErrorCode::kValidationFailed);
}

TEST_F(DeviceTableTest, TakesNoOtherQuery) {
  const absl::StatusOr<QueryAnswer> answer =
      table_.Answer(Query(wsc::QueryType::kRdmGet));
  ASSERT_TRUE(answer.ok());
  EXPECT_EQ(answer->status, wsc::AnswerStatus::kNotSupported);
}

TEST_F(DeviceTableTest, ALongListLosesDetailsThenDevices) {
  const std::string text(20000, 'x');
  for (const char* id : {"a", "b", "c", "d"}) {
    table_.Put({.id = id,
                .name = "",
                .address = Json::object(),
                .details = {{"text", text}}});
  }
  const absl::StatusOr<QueryAnswer> answer =
      table_.Answer(Query(wsc::QueryType::kDiscover));
  ASSERT_TRUE(answer.ok());
  EXPECT_EQ(answer->status, wsc::AnswerStatus::kPartial);
  EXPECT_LE(answer->data.size(), 65527u);
  const Json list = ListOf(*answer);
  ASSERT_EQ(list.size(), 4u);
  EXPECT_TRUE(list[2].contains("details"));
  EXPECT_FALSE(list[3].contains("details"));

  std::vector<Json> many(3000, {{"id", std::string(100, 'i')}});
  EXPECT_LE(DeviceListAnswer(many).data.size(), 65527u);
}

}  // namespace
}  // namespace wsc_server

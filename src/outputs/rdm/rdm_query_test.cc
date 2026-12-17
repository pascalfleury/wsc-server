#include "src/outputs/rdm/rdm_query.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::Optional;

constexpr std::array<uint8_t, 6> kGateway = {10, 0, 0, 5, 0x19, 0x36};

wsc::Packet Query(wsc::QueryType type, std::string_view target,
                  std::span<const uint8_t> data = {}) {
  return {
      .header = {.flags = wsc::flags::kTransport | wsc::flags::kGateway,
                 .id = 1},
      .transport = wsc::TransportDescriptor{.protocol = wsc::Protocol::kRdm,
                                            .iface = wsc::Iface::kUdp,
                                            .addr_type = wsc::AddrType::kNone,
                                            .addr_data = {},
                                            .params = {}},
      .body =
          wsc::StateQuery{.type = type, .target_id = target, .extra = data}};
}

TEST(RdmQueryTest, ReadsGetSetAndDiscover) {
  constexpr std::array<uint8_t, 2> kData = {0, 5};
  const absl::StatusOr<RdmQuery> get =
      ParseRdmQuery(Query(wsc::QueryType::kRdmGet, "6574:00000001/60", kData));
  ASSERT_TRUE(get.ok()) << get.status();
  EXPECT_EQ(get->kind, RdmQuery::Kind::kGet);
  EXPECT_EQ(get->uid, (rdm::Uid{.manufacturer = 0x6574, .device = 1}));
  EXPECT_EQ(get->pid, 0x60);
  EXPECT_EQ(get->sub_device, 0);
  EXPECT_THAT(get->data, ElementsAre(0, 5));
  EXPECT_FALSE(get->gateway.has_value());

  const absl::StatusOr<RdmQuery> set = ParseRdmQuery(
      Query(wsc::QueryType::kRdmSet, "6574:00000001/00F0/ffff", kData));
  ASSERT_TRUE(set.ok()) << set.status();
  EXPECT_EQ(set->kind, RdmQuery::Kind::kSet);
  EXPECT_EQ(set->sub_device, 0xFFFF);

  wsc::Packet discover = Query(wsc::QueryType::kDiscover, "");
  if (!discover.transport) FAIL();
  discover.transport->addr_type = wsc::AddrType::kIpv4;
  discover.transport->addr_data = kGateway;
  const absl::StatusOr<RdmQuery> all = ParseRdmQuery(discover);
  ASSERT_TRUE(all.ok()) << all.status();
  EXPECT_EQ(all->kind, RdmQuery::Kind::kDiscover);
  EXPECT_THAT(all->gateway, Optional(ElementsAre(10, 0, 0, 5)));
}

TEST(RdmQueryTest, RejectsWhatItCannotSend) {
  const auto error = [](const wsc::Packet& packet) {
    return wsc::GetErrorCode(ParseRdmQuery(packet).status());
  };
  for (const char* target :
       {"", "6574:00000001", "6574:00000001/", "6574:00000001/0060/",
        "6574:00000001/0060/0/0", "6574:00000001/10060", "6574:00000001/xy",
        "00000001/0060",
        "ffff:ffffffff/0060",     // every device
        "6574:ffffffff/0060",     // every device of a manufacturer
        "6574:00000001/0000",     // no parameter
        "6574:00000001/0020"}) {  // QUEUED_MESSAGE: the server's own
    EXPECT_THAT(error(Query(wsc::QueryType::kRdmGet, target)),
                Optional(wsc::ErrorCode::kValidationFailed))
        << target;
  }
  const std::vector<uint8_t> too_long(232);
  EXPECT_TRUE(
      error(Query(wsc::QueryType::kRdmSet, "6574:00000001/0060", too_long)));
  EXPECT_TRUE(error(Query(wsc::QueryType{0x90}, "6574:00000001/0060")));
  wsc::Packet url = Query(wsc::QueryType::kDiscover, "");
  if (!url.transport) FAIL();
  url.transport->addr_type = wsc::AddrType::kUrl;
  EXPECT_TRUE(error(url));
  wsc::Packet channels = Query(wsc::QueryType::kDiscover, "");
  channels.body = wsc::StreamChannels{};
  EXPECT_TRUE(error(channels));
}

TEST(RdmQueryTest, AnswersWithTheRawDataAndAStatus) {
  const auto status = [](RdmResult::Outcome outcome) {
    return FormatAnswer(RdmQuery{}, {.outcome = outcome, .data = {}}).status;
  };
  EXPECT_EQ(status(RdmResult::Outcome::kAck), wsc::AnswerStatus::kSuccess);
  EXPECT_EQ(status(RdmResult::Outcome::kNack), wsc::AnswerStatus::kError);
  EXPECT_EQ(status(RdmResult::Outcome::kTruncated),
            wsc::AnswerStatus::kPartial);
  EXPECT_EQ(status(RdmResult::Outcome::kNoAnswer),
            wsc::AnswerStatus::kNotFound);
  EXPECT_EQ(status(RdmResult::Outcome::kBusy), wsc::AnswerStatus::kBusy);
  const QueryAnswer answer = FormatAnswer(
      RdmQuery{}, {.outcome = RdmResult::Outcome::kNack, .data = {0, 6}});
  EXPECT_EQ(answer.format, wsc::AnswerFormat::kRaw);
  EXPECT_THAT(answer.data, ElementsAre(0, 6));
}

TEST(RdmQueryTest, ReadsWhichUsbOutputs) {
  constexpr std::array<uint8_t, 4> kUsb = {0x04, 0x03, 0x60, 0x01};
  wsc::Packet packet = Query(wsc::QueryType::kDiscover, "");
  if (!packet.transport) FAIL();
  wsc::TransportDescriptor& td = *packet.transport;
  td.iface = wsc::Iface::kUsb;
  absl::StatusOr<RdmQuery> query = ParseRdmQuery(packet);
  ASSERT_TRUE(query.ok()) << query.status();
  EXPECT_EQ(query->transport, RdmQuery::Transport::kUsb);
  EXPECT_FALSE(query->usb_id.has_value());

  td.addr_type = wsc::AddrType::kUsb;
  td.addr_data = kUsb;
  query = ParseRdmQuery(packet);
  ASSERT_TRUE(query.ok()) << query.status();
  EXPECT_THAT(query->usb_id,
              Optional(usb_dmx::UsbId{.vendor = 0x0403, .product = 0x6001}));

  td.iface = wsc::Iface::kSerial;
  td.addr_type = wsc::AddrType::kSerial;
  td.addr_data = std::span(kUsb).first(1);
  query = ParseRdmQuery(packet);
  ASSERT_TRUE(query.ok()) << query.status();
  EXPECT_THAT(query->serial_port, Optional(4));

  // An address of the other kind of line.
  td.iface = wsc::Iface::kUdp;
  EXPECT_FALSE(ParseRdmQuery(packet).ok());
  td.iface = wsc::Iface::kUsb;
  td.addr_type = wsc::AddrType::kIpv4;
  td.addr_data = kGateway;
  EXPECT_FALSE(ParseRdmQuery(packet).ok());
}

TEST(RdmQueryTest, ListsDevicesAsJson) {
  const RdmDevice device = {
      .uid = {.manufacturer = 0x6574, .device = 1},
      .port = GatewayPort{.ip = {10, 0, 0, 5}, .port_address = 3},
      .last_seen = {}};
  const auto text = [](const QueryAnswer& answer) {
    return std::string(answer.data.begin(), answer.data.end());
  };
  EXPECT_EQ(text(FormatAnswer(RdmQuery{}, std::vector<RdmDevice>{})), "[]");
  const QueryAnswer one =
      FormatAnswer(RdmQuery{}, std::vector<RdmDevice>{device});
  EXPECT_EQ(one.format, wsc::AnswerFormat::kJson);
  EXPECT_EQ(one.status, wsc::AnswerStatus::kSuccess);
  EXPECT_EQ(text(one), R"([{"address":{"ip":"10.0.0.5","port_address":3},)"
                       R"("id":"6574:00000001","protocol":"rdm"}])");

  const RdmDevice usb = {
      .uid = {.manufacturer = 0x6574, .device = 2},
      .port = UsbPort{.port_id = 4,
                      .usb_id = {.vendor = 0x0403, .product = 0x6001}},
      .last_seen = {}};
  EXPECT_EQ(text(FormatAnswer(RdmQuery{}, std::vector<RdmDevice>{usb})),
            R"([{"address":{"port_id":4,"usb_id":"0403:6001"},)"
            R"("id":"6574:00000002","protocol":"rdm"}])");

  const RdmDevice behind_rdmnet = {
      .uid = {.manufacturer = 0x6574, .device = 3},
      .port = RdmnetPort{.gateway = {.manufacturer = 0x1111, .device = 9},
                         .endpoint = 2},
      .last_seen = {}};
  EXPECT_EQ(text(FormatAnswer(RdmQuery{}, std::vector{behind_rdmnet})),
            R"([{"address":{"endpoint":2,"gateway":"1111:00000009"},)"
            R"("id":"6574:00000003","protocol":"rdm"}])");

  // More than one answer holds: cut at an entry, and said so.
  const QueryAnswer many =
      FormatAnswer(RdmQuery{}, std::vector<RdmDevice>(2000, device));
  EXPECT_EQ(many.status, wsc::AnswerStatus::kPartial);
  EXPECT_LE(many.data.size(), 65527u);
  EXPECT_GT(many.data.size(), 65000u);
  EXPECT_TRUE(text(many).ends_with("}]"));
}

}  // namespace
}  // namespace wsc_server

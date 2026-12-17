#include "src/outputs/rdm/rdm_adapter.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/testing/fake_reply_sink.h"
#include "src/metrics/metrics.h"
#include "src/rdm/rdm.h"
#include "src/routing/message.h"
#include "testing/fake_datagram_sender.h"
#include "testing/fake_dmx_ports.h"

namespace wsc_server {
namespace {

using ::testing::AllOf;
using ::testing::HasSubstr;
using ::testing::Not;
using ::testing::Optional;
using ::testing::SizeIs;

constexpr usb_dmx::UsbId kPro = {.vendor = 0x0403, .product = 0x6001};
constexpr usb_dmx::UsbId kOther = {.vendor = 0x0403, .product = 0x6015};

rdm::Uid Device(uint32_t id) { return {.manufacturer = 0x6574, .device = id}; }

usb_dmx::DeviceEntry Entry(const usb_dmx::UsbId& id,
                           const std::vector<uint32_t>& port_ids) {
  usb_dmx::DeviceEntry entry;
  entry.id = id;
  for (const uint32_t port_id : port_ids) {
    entry.ports.emplace_back().port_id = port_id;
  }
  return entry;
}

// Three USB DMX outputs, each with the RDM device of its number.
class RdmAdapterTest : public ::testing::Test {
 protected:
  RdmAdapterTest() {
    ports_.table.devices = {Entry(kPro, {1}), Entry(kOther, {2, 3})};
    for (const uint32_t id : {1u, 2u, 3u}) {
      adapter_.OnUsbDevices(id, {Device(id)});
    }
    Run();
  }
  void Run() {
    io_.restart();
    io_.poll();
  }
  std::shared_ptr<FakeReplySink> Submit(wsc::QueryType type,
                                        std::string_view target,
                                        wsc::Iface iface,
                                        wsc::AddrType addr_type,
                                        std::span<const uint8_t> address) {
    auto sink = std::make_shared<FakeReplySink>();
    adapter_.Submit({.frame = std::make_shared<Frame>(1),
                     .packet = {.header = {.flags = wsc::flags::kTransport |
                                                    wsc::flags::kGateway,
                                           .id = 1},
                                .transport =
                                    wsc::TransportDescriptor{
                                        .protocol = wsc::Protocol::kRdm,
                                        .iface = iface,
                                        .addr_type = addr_type,
                                        .addr_data = address,
                                        .params = {}},
                                .body = wsc::StateQuery{.type = type,
                                                        .target_id = target,
                                                        .extra = {}}},
                     .reply = sink});
    Run();
    return sink;
  }
  std::string Discover(wsc::Iface iface,
                       wsc::AddrType addr_type = wsc::AddrType::kNone,
                       std::span<const uint8_t> address = {}) {
    const auto sink =
        Submit(wsc::QueryType::kDiscover, "", iface, addr_type, address);
    if (sink->answers.size() != 1) return "no answer";
    const std::vector<uint8_t>& data = sink->answers[0].answer.data;
    return {data.begin(), data.end()};
  }

  asio::io_context io_;
  SystemClock clock_;
  Metrics metrics_;
  FakeDatagramSender sender_;
  usb_dmx::FakeDmxPortDirectory ports_;
  RdmAdapter adapter_{io_.get_executor(),
                      clock_,
                      RdmConfig{.enabled = true,
                                .server = {.manufacturer = 0x7FF0, .device = 1},
                                .artnet = false},
                      sender_,
                      ports_,
                      metrics_};
};

TEST_F(RdmAdapterTest, DiscoverListsTheOutputsTheAddressNames) {
  EXPECT_THAT(Discover(wsc::Iface::kUsb),
              AllOf(HasSubstr("6574:00000001"), HasSubstr("6574:00000002"),
                    HasSubstr("6574:00000003")));
  constexpr std::array<uint8_t, 4> kUsb = {0x04, 0x03, 0x60, 0x15};
  EXPECT_THAT(Discover(wsc::Iface::kUsb, wsc::AddrType::kUsb, kUsb),
              AllOf(Not(HasSubstr("6574:00000001")), HasSubstr("6574:00000002"),
                    HasSubstr("6574:00000003")));
  constexpr std::array<uint8_t, 1> kThird = {2};
  EXPECT_THAT(
      Discover(wsc::Iface::kSerial, wsc::AddrType::kSerial, kThird),
      AllOf(Not(HasSubstr("6574:00000002")), HasSubstr(R"("port_id":3)")));
  constexpr std::array<uint8_t, 1> kNone = {3};
  EXPECT_EQ(Discover(wsc::Iface::kSerial, wsc::AddrType::kSerial, kNone), "[]");
}

TEST_F(RdmAdapterTest, SendsAGetToThePortOfTheDevice) {
  const auto sink = Submit(wsc::QueryType::kRdmGet, "6574:00000003/0060",
                           wsc::Iface::kUsb, wsc::AddrType::kNone, {});
  ASSERT_THAT(ports_.rdm, SizeIs(1));
  EXPECT_EQ(ports_.rdm[0].first, 3u);
  EXPECT_THAT(sink->answers, SizeIs(0));  // the device has not answered yet
}

TEST_F(RdmAdapterTest, WithoutTheArtNetPortOnlyUsbWorks) {
  const auto sink = Submit(wsc::QueryType::kDiscover, "", wsc::Iface::kUdp,
                           wsc::AddrType::kNone, {});
  ASSERT_THAT(sink->results, SizeIs(1));
  EXPECT_THAT(wsc::GetErrorCode(sink->results[0].status),
              Optional(wsc::ErrorCode::kConfigError));
}

}  // namespace
}  // namespace wsc_server

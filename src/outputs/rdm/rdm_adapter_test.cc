#include "src/outputs/rdm/rdm_adapter.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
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
#include "src/outputs/rdm/rdm_port.h"
#include "src/outputs/rdm/rdmnet_rdm.h"
#include "src/outputs/rdm/usb_rdm.h"
#include "src/rdm/rdm.h"
#include "src/rdmnet/controller.h"
#include "src/rdmnet/link.h"
#include "src/routing/message.h"
#include "testing/captured_log.h"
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
    usb_dmx::DmxPortEntry& port = entry.ports.emplace_back();
    port.port_id = port_id;
    port.number = port_id - 1;
  }
  return entry;
}

class FakeCommandSender final : public rdmnet::CommandSender {
 public:
  void Send(uint32_t id, rdmnet::Command command) override {
    sent.emplace_back(id, std::move(command));
  }
  std::vector<std::pair<uint32_t, rdmnet::Command>> sent;
};

// Three USB DMX outputs, each with the RDM device of its number.
class RdmAdapterTest : public ::testing::Test {
 protected:
  RdmAdapterTest() {
    ports_.table.devices = {Entry(kPro, {1}), Entry(kOther, {2, 3})};
    for (const uint32_t id : {1u, 2u, 3u}) {
      usb_.OnDevices(id, id == 1 ? kPro : kOther, {Device(id)});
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
                                        std::span<const uint8_t> address,
                                        uint16_t more_flags = 0) {
    auto sink = std::make_shared<FakeReplySink>();
    adapter_.Submit(
        {.frame = std::make_shared<Frame>(1),
         .packet = {.header = {.flags = static_cast<uint16_t>(
                                   wsc::flags::kTransport |
                                   wsc::flags::kGateway | more_flags),
                               .id = 1},
                    .transport =
                        wsc::TransportDescriptor{
                            .protocol = wsc::Protocol::kRdm,
                            .iface = iface,
                            .addr_type = addr_type,
                            .addr_data = address,
                            .params = {}},
                    .body =
                        wsc::StateQuery{
                            .type = type, .target_id = target, .extra = {}}},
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
  usb_dmx::FakeDmxPortDirectory ports_;
  FakeCommandSender rdmnet_;
  std::vector<rdmnet::Answer> parameters_;
  std::vector<std::pair<rdm::Uid, bool>> changes_;
  RdmAdapter adapter_{
      io_.get_executor(), clock_,
      RdmConfig{.enabled = true,
                .server = {.manufacturer = 0x7FF0, .device = 1},
                .on_change =
                    [this](const RdmDevice& device, bool present) {
                      changes_.emplace_back(device.uid, present);
                    },
                .on_parameter =
                    [this](const rdmnet::Answer& answer) {
                      parameters_.push_back(answer);
                    }},
      metrics_};
  UsbRdm usb_{adapter_, ports_, metrics_};
  RdmnetRdm broker_{adapter_, rdmnet_, 4096};
  rdmnet::LinkEvents link_ = broker_.Events();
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

// F-17
TEST_F(RdmAdapterTest, IgnoresMulticastWithAWarning) {
  const CapturedLog log;
  Submit(wsc::QueryType::kRdmGet, "6574:00000003/0060", wsc::Iface::kUsb,
         wsc::AddrType::kNone, {}, wsc::flags::kMulticast);
  EXPECT_THAT(ports_.rdm, SizeIs(1));
  EXPECT_THAT(log.messages(), ElementsAre(HasSubstr("RDM has no multicast")));
}

// The sink that joins the replies of several servers lives only in the reply.
TEST_F(RdmAdapterTest, KeepsAReplyThatNobodyElseKeeps) {
  auto sink = std::make_shared<FakeReplySink>();
  const std::weak_ptr<FakeReplySink> alive = sink;
  adapter_.Submit(
      {.frame = std::make_shared<Frame>(1),
       .packet = {.header = {.flags =
                                 wsc::flags::kTransport | wsc::flags::kGateway,
                             .id = 1},
                  .transport =
                      wsc::TransportDescriptor{
                          .protocol = wsc::Protocol::kRdm,
                          .iface = wsc::Iface::kUsb,
                          .addr_type = wsc::AddrType::kNone,
                          .addr_data = {},
                          .params = {}},
                  .body = wsc::StateQuery{.type = wsc::QueryType::kRdmGet,
                                          .target_id = "6574:00000003/0060",
                                          .extra = {}}},
       .reply = Reply::Keeping(std::move(sink))});
  Run();
  EXPECT_FALSE(alive.expired());  // the device has not answered yet
}

TEST_F(RdmAdapterTest, ReportsEachDeviceOnceWhenItComesAndGoes) {
  using ::testing::ElementsAre;
  EXPECT_THAT(changes_, ElementsAre(std::pair(Device(1), true),
                                    std::pair(Device(2), true),
                                    std::pair(Device(3), true)));
  changes_.clear();
  usb_.OnDevices(1, kPro, {Device(1)});  // checked again
  usb_.OnDevices(3, kOther, {});
  Run();
  EXPECT_THAT(changes_, ElementsAre(std::pair(Device(3), false)));
}

TEST_F(RdmAdapterTest, WithoutTheArtNetPortUdpIsRefused) {
  const auto sink = Submit(wsc::QueryType::kDiscover, "", wsc::Iface::kUdp,
                           wsc::AddrType::kNone, {});
  ASSERT_THAT(sink->results, SizeIs(1));
  EXPECT_THAT(wsc::GetErrorCode(sink->results[0].status),
              Optional(wsc::ErrorCode::kConfigError));
}

TEST_F(RdmAdapterTest, CarriesAGetThroughTheRdmnetBroker) {
  constexpr std::array<uint8_t, 6> kBroker = {10, 0, 0, 9, 0x22, 0xB8};
  const auto get = [&] {
    return Submit(wsc::QueryType::kRdmGet, "6574:00000009/0060",
                  wsc::Iface::kTcp, wsc::AddrType::kIpv4, kBroker);
  };
  const auto no_broker = get();
  ASSERT_THAT(no_broker->results, SizeIs(1));
  EXPECT_THAT(wsc::GetErrorCode(no_broker->results[0].status),
              Optional(wsc::ErrorCode::kNoRoute));

  link_.on_broker(rdmnet::BrokerAddress{.ip = {10, 0, 0, 9}, .port = 8888});
  link_.on_devices({Device(9)});
  Run();
  rdmnet_.sent.clear();  // the question for its endpoints
  const auto sink = get();
  ASSERT_THAT(rdmnet_.sent, SizeIs(1));
  EXPECT_EQ(rdmnet_.sent[0].second.uid, Device(9));
  EXPECT_EQ(rdmnet_.sent[0].second.pid, 0x0060);
  link_.on_answer({.sequence = rdmnet_.sent[0].first,
                   .gateway = Device(9),
                   .uid = Device(9),
                   .pid = 0x0060,
                   .data = {1, 2}});
  Run();
  ASSERT_THAT(sink->answers, SizeIs(1));
  EXPECT_THAT(sink->answers[0].answer.data, testing::ElementsAre(1, 2));
  EXPECT_THAT(parameters_, SizeIs(0));

  // The Broker goes while a GET waits.
  const auto late = get();
  link_.on_broker(std::nullopt);
  Run();
  ASSERT_THAT(late->answers, SizeIs(1));
  EXPECT_EQ(late->answers[0].answer.status, wsc::AnswerStatus::kNotFound);
  EXPECT_EQ(Discover(wsc::Iface::kTcp), "[]");
}

TEST_F(RdmAdapterTest, PassesOnWhatRdmnetDevicesReport) {
  link_.on_answer({.sequence = std::nullopt,
                   .gateway = Device(9),
                   .uid = Device(9),
                   .pid = 0x00F0,
                   .data = {0, 7}});
  // About the tables, which the adapter keeps itself.
  link_.on_answer({.sequence = std::nullopt,
                   .gateway = Device(9),
                   .uid = Device(9),
                   .pid = 0x0901,
                   .data = {0, 0, 0, 1}});
  Run();
  ASSERT_THAT(parameters_, SizeIs(1));
  EXPECT_EQ(parameters_[0].pid, 0x00F0);
}

}  // namespace
}  // namespace wsc_server

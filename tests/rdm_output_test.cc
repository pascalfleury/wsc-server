// Real sockets over loopback (CODING.org: only in tests/): the RDM module
// with the Art-Net listener, against a small Art-Net gateway with one device.
// And the RDM module with the USB DMX service, against a fake Enttec Pro.
#include <array>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/packet_handler.h"
#include "src/artnet/artnet.h"
#include "src/metrics/metrics.h"
#include "src/outputs/artnet/artnet_listener.h"
#include "src/outputs/rdm/artnet_rdm.h"
#include "src/outputs/rdm/rdm_adapter.h"
#include "src/outputs/rdm/usb_rdm.h"
#include "src/platform/ip_address.h"
#include "src/rdm/rdm.h"
#include "src/routing/message.h"
#include "src/usb_dmx/usb_dmx_service.h"
#include "testing/fake_datagram_sender.h"
#include "testing/fake_device_scanner.h"
#include "testing/fake_dmx_ports.h"
#include "testing/fake_rdm_widget.h"
#include "testing/fake_serial_port.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;

constexpr std::array<uint8_t, 6> kDevice = {0x65, 0x74, 0, 0, 0, 1};
constexpr auto kWait = std::chrono::seconds(5);

// A gateway on a free loopback port, with one device on Port-Address 3 that
// answers every GET with its PID.
class Gateway {
 public:
  Gateway() {
    asio::error_code ec;
    EXPECT_FALSE(socket_.open(asio::ip::udp::v4(), ec)) << ec.message();
    EXPECT_FALSE(socket_.bind({asio::ip::make_address_v4("127.0.0.1"), 0}, ec))
        << ec.message();
    port_ = socket_.local_endpoint(ec).port();
    Receive();
    runner_ = std::jthread([this] { io_.run(); });
  }
  ~Gateway() { io_.stop(); }
  Gateway(const Gateway&) = delete;
  Gateway& operator=(const Gateway&) = delete;

  [[nodiscard]] uint16_t port() const { return port_; }

 private:
  void Receive() {
    socket_.async_receive_from(asio::buffer(buffer_), from_,
                               [this](const asio::error_code& ec, size_t size) {
                                 if (ec) return;
                                 OnPacket(std::span(buffer_).first(size));
                                 Receive();
                               });
  }

  void OnPacket(std::span<const uint8_t> p) {
    std::vector<uint8_t> out = {'A', 'r', 't', '-', 'N', 'e', 't', 0, 0};
    if (p[9] == 0x20) {  // ArtPoll: one output port with RDM
      // Built at its size: growing `out` trips GCC 13's -Warray-bounds.
      std::vector<uint8_t> reply(artnet::kPollReplySize);
      std::ranges::copy(out, reply.begin());
      out = std::move(reply);
      out[9] = 0x21;
      std::ranges::copy(Ipv4Address{127, 0, 0, 1}, &out[10]);
      out[23] = 0x02;
      out[174] = 0x80;
      out[190] = 0x03;
      out[211] = 1;
    } else if (p[9] == 0x80) {  // ArtTodRequest: the device
      EXPECT_EQ(p[24], 3);
      out.insert(out.end(),
                 {0x81, 0, 14, 1, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 3, 0, 1, 0, 1});
      out.insert(out.end(), kDevice.begin(), kDevice.end());
    } else if (p[9] == 0x83) {  // ArtRdm: an ACK with the PID as its data;
                                // a start address of 7 from its queue
      out.assign(p.begin(), p.begin() + artnet::kRdmHeaderSize);
      const std::span<const uint8_t> request =
          p.subspan(artnet::kRdmHeaderSize);
      std::vector<uint8_t> m(request.begin(), request.begin() + 23);
      for (size_t i = 0; i < 6; ++i) std::swap(m[2 + i], m[8 + i]);
      m[1] = 26;
      m[15] = 0;
      ++m[19];
      m[22] = 2;
      if (m[20] == 0x00 && m[21] == 0x20) {  // QUEUED_MESSAGE
        m[21] = 0xF0;                        // DMX_START_ADDRESS
        m.insert(m.end(), {0x00, 0x07});
      } else {
        m.insert(m.end(), {request[20], request[21]});
      }
      unsigned sum = 0xCC;
      for (const uint8_t b : m) sum += b;
      m.push_back(static_cast<uint8_t>(sum >> 8));
      m.push_back(static_cast<uint8_t>(sum & 0xFF));
      out.insert(out.end(), m.begin(), m.end());
    } else {
      return;
    }
    asio::error_code ec;
    socket_.send_to(asio::buffer(out), from_, 0, ec);
    EXPECT_FALSE(ec) << ec.message();
  }

  asio::io_context io_;
  asio::ip::udp::socket socket_{io_};
  uint16_t port_ = 0;
  asio::ip::udp::endpoint from_;
  std::array<uint8_t, 1500> buffer_{};
  std::jthread runner_;  // last: joins before the rest goes
};

// Sends from the listener to the gateway's port instead of 6454.
class ToGateway final : public DatagramSender {
 public:
  ToGateway(DatagramSender& listener, uint16_t port)
      : listener_(listener), port_(port) {}
  absl::Status Send(const Ipv4Endpoint& to,
                    std::span<const uint8_t> datagram) override {
    EXPECT_EQ(to.port, artnet::kPort);
    return listener_.Send({.address = to.address, .port = port_}, datagram);
  }

 private:
  DatagramSender& listener_;
  const uint16_t port_;
};

class PromiseSink final : public ReplySink {
 public:
  void OnResult(const wsc::Header&, const absl::Status& status) override {
    ADD_FAILURE() << status;
  }
  void OnAnswer(const wsc::Header&, QueryAnswer answer) override {
    answer_.set_value(std::move(answer));
  }
  std::optional<QueryAnswer> Wait() {
    std::future<QueryAnswer> future = answer_.get_future();
    if (future.wait_for(kWait) != std::future_status::ready) {
      return std::nullopt;
    }
    return future.get();
  }

 private:
  std::promise<QueryAnswer> answer_;
};

std::optional<QueryAnswer> Ask(RdmAdapter& rdm, wsc::QueryType type,
                               std::string_view target,
                               wsc::Iface iface = wsc::Iface::kUdp) {
  const auto sink = std::make_shared<PromiseSink>();
  rdm.Submit({.frame = std::make_shared<Frame>(1),
              .packet = {.header = {.flags = wsc::flags::kTransport |
                                             wsc::flags::kGateway,
                                    .id = 1},
                         .transport =
                             wsc::TransportDescriptor{
                                 .protocol = wsc::Protocol::kRdm,
                                 .iface = iface,
                                 .addr_type = wsc::AddrType::kNone,
                                 .addr_data = {},
                                 .params = {}},
                         .body = wsc::StateQuery{.type = type,
                                                 .target_id = target,
                                                 .extra = {}}},
              .reply = sink});
  return sink->Wait();
}

TEST(RdmOutputTest, FindsADeviceAndReadsAParameterThroughAnArtNetGateway) {
  Gateway gateway;
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  const SystemClock clock;
  Metrics metrics;
  absl::StatusOr<std::unique_ptr<ArtNetListener>> listener =
      ArtNetListener::Create(
          io.get_executor(),
          {.port = 0,
           .poll_to = {{.address = {127, 0, 0, 1}, .port = gateway.port()}},
           .always_poll = true});
  ASSERT_TRUE(listener.ok()) << listener.status();
  ToGateway sender(**listener, gateway.port());
  std::promise<RdmDevice> found;
  std::promise<rdmnet::Answer> changed;
  bool reported = false;  // the device reports it at every poll
  RdmAdapter rdm(io.get_executor(), clock,
                 RdmConfig{.enabled = true,
                           .server = {.manufacturer = 0x7FF0, .device = 1},
                           .on_change =
                               [&found](const RdmDevice& device, bool present) {
                                 EXPECT_TRUE(present);
                                 found.set_value(device);
                               },
                           .on_parameter =
                               [&](const rdmnet::Answer& answer) {
                                 if (!std::exchange(reported, true)) {
                                   changed.set_value(answer);
                                 }
                               }},
                 metrics);
  ArtNetRdm artnet(rdm, sender, {}, 4096, metrics);
  (*listener)->Start(
      {.on_node = [&](const artnet::Node& node) { artnet.OnNode(node); },
       .on_tod = [&](const auto& from,
                     const auto& tod) { artnet.OnTodData(from, tod); },
       .on_rdm = [&](const auto& from,
                     const auto& packet) { artnet.OnRdm(from, packet); }});
  std::jthread runner([&io] { io.run(); });

  std::future<RdmDevice> device = found.get_future();
  const bool seen = device.wait_for(kWait) == std::future_status::ready;
  const std::optional<QueryAnswer> list =
      Ask(rdm, wsc::QueryType::kDiscover, "");
  const std::optional<QueryAnswer> value =
      Ask(rdm, wsc::QueryType::kRdmGet, "6574:00000001/0060");
  const std::optional<QueryAnswer> unknown =
      Ask(rdm, wsc::QueryType::kRdmGet, "6574:00000002/0060");
  // A change made at the device, found by polling its queue.
  std::future<rdmnet::Answer> change = changed.get_future();
  const bool polled = change.wait_for(kWait) == std::future_status::ready;
  work.reset();
  io.stop();
  runner.join();

  ASSERT_TRUE(seen) << "no device within 5 s";
  EXPECT_EQ(device.get().port,
            (RdmPort{GatewayPort{.ip = {127, 0, 0, 1}, .port_address = 3}}));
  if (!list || !value || !unknown) FAIL() << "a query got no answer";
  EXPECT_EQ(std::string(list->data.begin(), list->data.end()),
            R"([{"address":{"ip":"127.0.0.1","port_address":3},)"
            R"("id":"6574:00000001","protocol":"rdm"}])");
  EXPECT_EQ(value->status, wsc::AnswerStatus::kSuccess);
  EXPECT_EQ(value->format, wsc::AnswerFormat::kRaw);
  EXPECT_THAT(value->data, ElementsAre(0x00, 0x60));
  EXPECT_EQ(unknown->status, wsc::AnswerStatus::kNotFound);
  ASSERT_TRUE(polled) << "no change reported within 5 s";
  const rdmnet::Answer answer = change.get();
  EXPECT_EQ(answer.uid, (rdm::Uid{.manufacturer = 0x6574, .device = 1}));
  EXPECT_EQ(answer.pid, 0x00F0);
  EXPECT_THAT(answer.data, ElementsAre(0x00, 0x07));
}

TEST(RdmOutputTest, FindsADeviceAndReadsAParameterThroughAUsbWidget) {
  constexpr rdm::Uid kUid = {.manufacturer = 0x6574, .device = 1};
  usb_dmx::FakeRdmWidget widget(0x0204);
  widget.WithLine(0, [&](rdm::FakeRdmLine& line) { line.devices[kUid] = {}; });
  usb_dmx::FakeDeviceScanner scanner;
  usb_dmx::FakeSerialPortOpener opener;
  opener.Line("/dev/ttyUSB0")->ReplyWith([&widget](std::span<const uint8_t> b) {
    return widget(b);
  });
  usb_dmx::UsbDeviceInfo info;
  info.id = {.vendor = 0x0403, .product = 0x6001};
  info.product = "DMX USB PRO";
  info.serial = "EN1";
  info.location = "1-1";
  info.port_path = "/dev/ttyUSB0";
  scanner.Set({info});

  asio::io_context io;
  auto work = asio::make_work_guard(io);
  const SystemClock clock;
  Metrics metrics;
  usb_dmx::UsbDmxConfig config;
  config.devices.push_back(
      {.device = "EN1", .kind = std::nullopt, .universes = {1}});
  usb_dmx::UsbDmxService service(scanner, opener, config,
                                 absl::Milliseconds(5));
  std::promise<RdmDevice> found;
  std::promise<void> lost;
  RdmAdapter rdm(io.get_executor(), clock,
                 RdmConfig{.enabled = true,
                           .server = {.manufacturer = 0x7FF0, .device = 1},
                           .on_change =
                               [&](const RdmDevice& device, bool present) {
                                 if (present) {
                                   found.set_value(device);
                                 } else {
                                   lost.set_value();
                                 }
                               }},
                 metrics);
  FakeDatagramSender no_artnet;
  const ArtNetRdm artnet(rdm, no_artnet, {}, 4096, metrics);
  UsbRdm usb(rdm, service, metrics);
  service.Start(nullptr,
                usb_dmx::RdmListener{
                    .controller = rdm.uid(),
                    .on_message =
                        [&usb](uint32_t port_id, std::vector<uint8_t> message) {
                          usb.OnRdm(port_id, std::move(message));
                        },
                    .on_devices =
                        [&usb](uint32_t port_id, const usb_dmx::UsbId& id,
                               std::vector<rdm::Uid> devices) {
                          usb.OnDevices(port_id, id, std::move(devices));
                        }});
  std::jthread runner([&io] { io.run(); });

  std::future<RdmDevice> device = found.get_future();
  const bool seen = device.wait_for(kWait) == std::future_status::ready;
  const std::optional<QueryAnswer> value =
      Ask(rdm, wsc::QueryType::kRdmGet, "6574:00000001/0060", wsc::Iface::kUsb);
  const std::optional<QueryAnswer> elsewhere =
      Ask(rdm, wsc::QueryType::kRdmGet, "6574:00000001/0060");
  scanner.Set({});  // unplugged
  const bool gone =
      lost.get_future().wait_for(kWait) == std::future_status::ready;
  service.Stop();
  work.reset();
  io.stop();
  runner.join();

  ASSERT_TRUE(seen) << "no device within 5 s";
  EXPECT_TRUE(gone);
  EXPECT_EQ(device.get().port,
            (RdmPort{UsbPort{.port_id = 1, .usb_id = info.id}}));
  if (!value || !elsewhere) FAIL() << "a query got no answer";
  EXPECT_EQ(value->status, wsc::AnswerStatus::kSuccess);
  EXPECT_THAT(value->data, ElementsAre(0x00, 0x60));
  // Iface UDP means Art-Net gateways only.
  EXPECT_EQ(elsewhere->status, wsc::AnswerStatus::kNotFound);
}

}  // namespace
}  // namespace wsc_server

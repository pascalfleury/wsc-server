// The RDM module through a real RDMnet Broker: ETC's, in this process, with
// a gateway of theirs that has one fixture on its port (endpoint 1).

#include <atomic>
#include <chrono>
#include <cstdint>
#include <future>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "etcpal/cpp/uuid.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/packet_handler.h"
#include "rdmnet/cpp/broker.h"
#include "rdmnet/device.h"
#include "src/metrics/metrics.h"
#include "src/outputs/rdm/rdm_adapter.h"
#include "src/outputs/rdm/rdmnet_rdm.h"
#include "src/rdm/rdm.h"
#include "src/rdmnet/link.h"
#include "src/routing/message.h"
#include "src/service/service.h"

namespace wsc_server {
namespace {

using ::testing::AllOf;
using ::testing::ElementsAre;
using ::testing::Field;
using ::testing::Optional;
using ::testing::SizeIs;

constexpr absl::Duration kWait = absl::Seconds(20);
constexpr rdm::Uid kServer = {.manufacturer = 0x7FF0, .device = 1};
constexpr RdmUid kGateway = {.manu = 0x1111, .id = 1};
constexpr RdmUid kFixture = {.manu = 0x6574, .id = 2};
constexpr std::string_view kGatewayText = "1111:00000001";

uint16_t FreePort() {
  asio::io_context io;
  const asio::ip::tcp::acceptor acceptor(io,
                                         {asio::ip::address_v4::loopback(), 0});
  return acceptor.local_endpoint().port();
}

etcpal::Uuid Cid(uint8_t last) {
  EtcPalUuid uuid{};
  uuid.data[0] = 1;
  uuid.data[15] = last;
  return uuid;
}

// Answers every GET with the parameter's ID, and the long one with 1000
// bytes, which take several messages.
constexpr uint16_t kLongPid = 0x8001;
void OnCommand(rdmnet_device_t /*handle*/, const RdmnetRdmCommand* command,
               RdmnetSyncRdmResponse* response, void* context) {
  auto& buffer = *static_cast<std::vector<uint8_t>*>(context);
  size_t size = 2;
  buffer[0] = static_cast<uint8_t>(command->rdm_header.param_id >> 8);
  buffer[1] = static_cast<uint8_t>(command->rdm_header.param_id);
  if (command->rdm_header.param_id == kLongPid) size = 1000;
  RDMNET_SYNC_SEND_RDM_ACK(response, size);
}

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
    if (future.wait_for(absl::ToChronoSeconds(kWait)) !=
        std::future_status::ready) {
      return std::nullopt;
    }
    return future.get();
  }

 private:
  std::promise<QueryAnswer> answer_;
};

class RdmnetTest : public ::testing::Test {
 protected:
  void SetUp() override {
    IgnoreBrokenPipes();  // as main does: the Broker goes away under the test
    const uint16_t port = FreePort();
    port_ = port;
    absl::StatusOr<std::unique_ptr<rdmnet::Link>> link = rdmnet::Link::Create(
        io_.get_executor(),
        {.cid = Uuid::FromBytes({2}),
         .uid = kServer,
         .scope = "default",
         .label = "test",
         .version = "1"},
        rdmnet::BrokerHost{.host = "broker", .port = port}, {},
        {.retry = absl::Milliseconds(200),
         .resolve = [this](const rdmnet::BrokerHost&,
                           const rdmnet::BrokerLookup::Done& done) {
           done(rdmnet::BrokerAddress{.ip = {127, 0, 0, 1}, .port = port_});
         }});
    ASSERT_TRUE(link.ok()) << link.status();
    link_ = *std::move(link);
    rdm_ = std::make_unique<RdmAdapter>(
        io_.get_executor(), clock_,
        RdmConfig{.enabled = true,
                  .server = kServer,
                  .on_change =
                      [this](const RdmDevice& device, bool present) {
                        const absl::MutexLock lock(mu_);
                        if (present) {
                          present_.insert(device.uid);
                        } else {
                          present_.erase(device.uid);
                        }
                      },
                  .on_parameter =
                      [this](const rdmnet::Answer& answer) {
                        const absl::MutexLock lock(mu_);
                        reported_.push_back(answer);
                      }},
        metrics_);
    rdmnet_ = std::make_unique<RdmnetRdm>(*rdm_, *link_, 4096);
    link_->Start(rdmnet_->Events());

    StartBroker();

    RdmnetDeviceConfig config;
    rdmnet_device_config_init(&config, kGateway.manu);
    config.cid = Cid(3).get();
    config.uid = kGateway;
    const auto ignore = [](auto...) {};
    rdmnet_device_set_callbacks(&config, ignore, ignore, ignore, OnCommand,
                                ignore, nullptr, &buffer_);
    config.response_buf = buffer_.data();
    config.scope_config.static_broker_addr.port = port;
    ETCPAL_IP_SET_V4_ADDRESS(&config.scope_config.static_broker_addr.ip,
                             0x7F000001);
    const RdmnetPhysicalEndpointResponder fixture = {
        .uid = kFixture, .control_field = 0, .binding_uid = {}};
    const RdmnetPhysicalEndpointConfig endpoint = {
        .endpoint_id = 1, .responders = &fixture, .num_responders = 1};
    config.physical_endpoints = &endpoint;
    config.num_physical_endpoints = 1;
    ASSERT_EQ(rdmnet_device_create(&config, &device_), kEtcPalErrOk);

    thread_ = std::jthread([this] { io_.run(); });
  }
  void TearDown() override {
    if (device_ != RDMNET_DEVICE_INVALID) {
      rdmnet_device_destroy(device_, kRdmnetDisconnectShutdown);
    }
    if (broker_) broker_->Shutdown();
    io_.stop();
    if (thread_.joinable()) thread_.join();
    link_.reset();  // also stops the library, which the others use
  }

  // At `port_`.
  void StartBroker() {
    ::rdmnet::Broker::Settings settings(Cid(1), ::rdm::Uid(0x1111, 100));
    settings.listen_port = port_;
    broker_ = std::make_unique<::rdmnet::Broker>();
    ASSERT_TRUE(broker_->Startup(settings).IsOk());
  }

  bool AwaitDevices(const std::set<rdm::Uid>& devices) {
    const auto there = [&] {
      mu_.AssertReaderHeld();
      return present_ == devices;
    };
    const absl::MutexLock lock(mu_);
    return mu_.AwaitWithTimeout(absl::Condition(&there), kWait);
  }
  std::optional<rdmnet::BrokerAddress> ConnectedTo() {
    std::promise<std::optional<rdmnet::BrokerAddress>> broker;
    rdm_->WithDevices([this, &broker](const std::vector<RdmDevice>&) {
      broker.set_value(rdmnet_->broker());
    });
    return broker.get_future().get();
  }
  std::optional<QueryAnswer> Ask(wsc::QueryType type, std::string_view target) {
    const auto sink = std::make_shared<PromiseSink>();
    rdm_->Submit({.frame = std::make_shared<Frame>(1),
                  .packet = {.header = {.flags = wsc::flags::kTransport |
                                                 wsc::flags::kGateway,
                                        .id = 1},
                             .transport =
                                 wsc::TransportDescriptor{
                                     .protocol = wsc::Protocol::kRdm,
                                     .iface = wsc::Iface::kTcp,
                                     .addr_type = wsc::AddrType::kNone,
                                     .addr_data = {},
                                     .params = {}},
                             .body = wsc::StateQuery{.type = type,
                                                     .target_id = target,
                                                     .extra = {}}},
                  .reply = sink});
    return sink->Wait();
  }

  const std::set<rdm::Uid> both_ = {
      {.manufacturer = kGateway.manu, .device = kGateway.id},
      {.manufacturer = kFixture.manu, .device = kFixture.id}};
  asio::io_context io_;
  asio::executor_work_guard<asio::io_context::executor_type> work_{
      io_.get_executor()};
  SystemClock clock_;
  Metrics metrics_;
  std::atomic<uint16_t> port_ = 0;  // where the host "broker" is
  absl::Mutex mu_;
  std::set<rdm::Uid> present_ ABSL_GUARDED_BY(mu_);
  std::vector<rdmnet::Answer> reported_ ABSL_GUARDED_BY(mu_);
  std::vector<uint8_t> buffer_ = std::vector<uint8_t>(1000);
  std::unique_ptr<RdmAdapter> rdm_;
  std::unique_ptr<RdmnetRdm> rdmnet_;
  std::unique_ptr<rdmnet::Link> link_;
  std::unique_ptr<::rdmnet::Broker> broker_;
  rdmnet_device_t device_ = RDMNET_DEVICE_INVALID;
  std::jthread thread_;
};

TEST_F(RdmnetTest, FindsTheFixtureBehindAGatewayAndReadsItsParameters) {
  ASSERT_TRUE(AwaitDevices(both_));
  for (const std::string_view uid :
       {std::string_view("6574:00000002"), kGatewayText}) {
    EXPECT_THAT(
        Ask(wsc::QueryType::kRdmGet, absl::StrCat(uid, "/8000")),
        Optional(AllOf(Field(&QueryAnswer::status, wsc::AnswerStatus::kSuccess),
                       Field(&QueryAnswer::data, ElementsAre(0x80, 0x00)))))
        << uid;
  }
  EXPECT_THAT(Ask(wsc::QueryType::kRdmGet, "6574:00000002/8001"),
              Optional(Field(&QueryAnswer::data, SizeIs(1000))));
}

TEST_F(RdmnetTest, HearsOfChangesWithoutAsking) {
  ASSERT_TRUE(AwaitDevices(both_));
  const std::vector<uint8_t> value = {0, 7};
  ASSERT_EQ(rdmnet_device_send_rdm_update(device_, 0, 0x00F0, value.data(),
                                          value.size()),
            kEtcPalErrOk);
  {
    const absl::MutexLock lock(mu_);
    const auto reported = [this] {
      mu_.AssertReaderHeld();
      return !reported_.empty();
    };
    ASSERT_TRUE(mu_.AwaitWithTimeout(absl::Condition(&reported), kWait));
    EXPECT_EQ(reported_[0].pid, 0x00F0);
    EXPECT_EQ(reported_[0].data, value);
  }
  // The fixture is unplugged.
  ASSERT_EQ(rdmnet_device_remove_physical_responders(device_, 1, &kFixture, 1),
            kEtcPalErrOk);
  EXPECT_TRUE(
      AwaitDevices({{.manufacturer = kGateway.manu, .device = kGateway.id}}));
}

TEST_F(RdmnetTest, LosesTheDevicesWithTheBroker) {
  ASSERT_TRUE(AwaitDevices(both_));
  broker_->Shutdown();
  broker_.reset();
  EXPECT_TRUE(AwaitDevices({}));
}

// The library knows only the address that it was given; a Broker that starts
// again may have another one, here another port.
TEST_F(RdmnetTest, FollowsABrokerThatComesBackAtAnotherAddress) {
  ASSERT_TRUE(AwaitDevices(both_));
  broker_->Shutdown();
  broker_.reset();
  ASSERT_TRUE(AwaitDevices({}));
  port_ = FreePort();
  StartBroker();
  const rdmnet::BrokerAddress moved = {.ip = {127, 0, 0, 1}, .port = port_};
  const absl::Time end = absl::Now() + kWait;
  while (ConnectedTo() != moved && absl::Now() < end) {
    absl::SleepFor(absl::Milliseconds(20));
  }
  EXPECT_THAT(ConnectedTo(), Optional(moved));
}

}  // namespace
}  // namespace wsc_server

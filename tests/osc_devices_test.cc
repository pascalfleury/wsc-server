// OSC devices from their DNS-SD services, with OSCQuery over loopback
// (CODING.org: real sockets only in tests/).
#include "src/outputs/osc/osc_devices.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <utility>

#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "gtest/gtest.h"
#include "httplib.h"
#include "libwsc_server/asio.h"
#include "src/common/config_error.h"
#include "src/discovery/mdns_browser.h"
#include "src/outputs/device_table.h"

namespace wsc_server {
namespace {

using config::Json;

constexpr absl::Duration kTimeout = absl::Seconds(2);

MdnsService Service(std::string type, uint16_t port) {
  return {.key = {.type = std::move(type), .name = "Desk"},
          .host = "127.0.0.1",
          .port = port,
          .txt = {}};
}

// Waits up to 5 s for `done`.
bool Eventually(auto done) {
  const absl::Time give_up = absl::Now() + absl::Seconds(5);
  while (!done()) {
    if (absl::Now() > give_up) return false;
    absl::SleepFor(absl::Milliseconds(5));
  }
  return true;
}

class OscDevicesTest : public ::testing::Test {
 protected:
  void SetUp() override {
    device_.Get("/", [this](const httplib::Request& request,
                            httplib::Response& response) {
      if (request.has_param("HOST_INFO")) {
        response.set_content(R"({"OSC_PORT": 9000})", "application/json");
        return;
      }
      ++asked_;
      absl::SleepFor(absl::Milliseconds(delay_ms_.load()));
      response.set_content(
          R"({"FULL_PATH": "/level", "TYPE": "f", "VALUE": [0.5]})",
          "application/json");
    });
    port_ = static_cast<uint16_t>(device_.bind_to_any_port("127.0.0.1"));
    thread_ = std::thread([this] { device_.listen_after_bind(); });
    device_.wait_until_ready();
  }
  void TearDown() override {
    device_.stop();
    thread_.join();
  }

  std::atomic<int> asked_ = 0;
  std::atomic<int> delay_ms_ = 0;  // before the device answers
  uint16_t port_ = 0;
  DeviceTable table_{"osc", {}, nullptr};

 private:
  httplib::Server device_;
  std::thread thread_;
};

TEST_F(OscDevicesTest, ListsServicesAndAsksThoseWithOscQuery) {
  OscDevices devices(table_, absl::Hours(1), kTimeout);
  devices.OnServices(
      {Service("_osc._udp", 9000), Service("_oscjson._tcp", port_)});
  // Listed at once, before any answer.
  EXPECT_EQ(table_.Entries().size(), 2u);
  EXPECT_TRUE(
      Eventually([&] { return table_.Entries()[1].contains("details"); }));
  EXPECT_EQ(table_.Entries(),
            Json::array({{{"protocol", "osc"},
                          {"id", "Desk._osc._udp"},
                          {"name", "Desk"},
                          {"address",
                           {{"host", "127.0.0.1"},
                            {"port", 9000},
                            {"service", "_osc._udp"}}}},
                         {{"protocol", "osc"},
                          {"id", "Desk._oscjson._tcp"},
                          {"name", "Desk"},
                          {"address",
                           {{"host", "127.0.0.1"},
                            {"port", port_},
                            {"service", "_oscjson._tcp"}}},
                          {"details",
                           {{"osc_port", 9000},
                            {"methods", Json::array({{{"path", "/level"},
                                                      {"type", "f"}}})}}}}}));
  // The same services again: not asked again.
  devices.OnServices({Service("_oscjson._tcp", port_)});
  EXPECT_EQ(table_.Entries().size(), 1u);
  EXPECT_TRUE(table_.Entries()[0].contains("details"));
  absl::SleepFor(absl::Milliseconds(50));
  EXPECT_EQ(asked_, 1);

  devices.OnServices({});
  EXPECT_EQ(table_.Entries().size(), 0u);
}

TEST_F(OscDevicesTest, AsksAgainAfterTheRefreshTime) {
  OscDevices devices(table_, absl::Milliseconds(20), kTimeout);
  devices.OnServices({Service("_oscjson._tcp", port_)});
  EXPECT_TRUE(Eventually([&] { return asked_ >= 3; }));
}

TEST_F(OscDevicesTest, WaitsForASlowDeviceAsLongAsItIsTold) {
  delay_ms_ = 400;
  {
    OscDevices impatient(table_, absl::Hours(1), absl::Milliseconds(100));
    impatient.OnServices({Service("_oscjson._tcp", port_)});
    EXPECT_TRUE(Eventually([&] { return asked_ == 1; }));
    absl::SleepFor(absl::Milliseconds(600));
    EXPECT_FALSE(table_.Entries()[0].contains("details"));
  }
  OscDevices patient(table_, absl::Hours(1), absl::Seconds(5));
  patient.OnServices({Service("_oscjson._tcp", port_)});
  EXPECT_TRUE(
      Eventually([&] { return table_.Entries()[0].contains("details"); }));
}

TEST_F(OscDevicesTest, StopsAtOnceWhileItWaits) {
  const absl::Time begin = absl::Now();
  { const OscDevices devices(table_, absl::Hours(1), kTimeout); }
  EXPECT_LT(absl::Now() - begin, absl::Seconds(2));
}

TEST_F(OscDevicesTest, StopsAtOnceWhileADeviceIsSilent) {
  asio::io_context io;
  asio::ip::tcp::acceptor silent(
      io, asio::ip::tcp::endpoint(asio::ip::make_address("127.0.0.1"), 0));
  asio::ip::tcp::socket asked(io);
  absl::Time start;
  {
    OscDevices devices(table_, absl::Hours(1), kTimeout);
    devices.OnServices(
        {Service("_oscjson._tcp", silent.local_endpoint().port())});
    asked = silent.accept();
    start = absl::Now();
  }
  EXPECT_LT(absl::Now() - start, absl::Milliseconds(300));
}

}  // namespace
}  // namespace wsc_server

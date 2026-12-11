#include "src/core/info.h"

#include <optional>
#include <vector>

#include "absl/time/time.h"
#include "gtest/gtest.h"

namespace wsc_server {
namespace {

using config::Json;

const absl::Time kNoon = absl::FromUnixSeconds(1765454400);  // 2025-12-11 12:00

TEST(InfoTest, SessionsCarryTransportPeerAndStart) {
  EXPECT_EQ(
      SessionsJson({{.transport = WsServer::SessionInfo::Transport::kWebRtc,
                     .peer = "10.0.0.5:51000",
                     .since = kNoon}}),
      Json::parse(R"([{"transport": "webrtc", "peer": "10.0.0.5:51000",
                             "since": "2025-12-11T12:00:00+00:00"}])"));
}

TEST(InfoTest, UsbDmxTableUsesStableNames) {
  usb_dmx::DeviceTable table;
  table.devices.push_back({.key = "0403:6001:EN1:0",
                           .by_serial = true,
                           .id = {.vendor = 0x0403, .product = 0x6001},
                           .manufacturer = "FTDI",
                           .product = "DMX USB PRO",
                           .serial = "EN1",
                           .port_path = "/dev/ttyUSB0",
                           .kind = "enttec_pro",
                           .confidence = "probed",
                           .state = usb_dmx::DeviceState::kNoAccess,
                           .error = "permission denied",
                           .ports = {{.port_id = 3,
                                      .index = 0,
                                      .universe = 7,
                                      .state = usb_dmx::PortState::kOffline,
                                      .error = ""},
                                     {.port_id = 4,
                                      .index = 1,
                                      .universe = std::nullopt,
                                      .state = usb_dmx::PortState::kUnassigned,
                                      .error = ""}}});
  table.warnings.push_back({.kind = usb_dmx::IdentityWarningKind::kSerialShared,
                            .devices = {"a", "b"},
                            .message = "two devices report serial EN1"});
  const Json json = UsbDmxJson(table);
  const Json& device = json["devices"][0];
  EXPECT_EQ(device["usb_id"], "0403:6001");
  EXPECT_EQ(device["state"], "no_access");
  EXPECT_EQ(device["ports"][0]["universe"], 7);
  EXPECT_EQ(device["ports"][0]["state"], "offline");
  EXPECT_EQ(device["ports"][1]["universe"], nullptr);
  EXPECT_EQ(device["ports"][1]["state"], "unassigned");
  EXPECT_EQ(json["warnings"][0]["kind"], "serial_shared");
  EXPECT_EQ(json["warnings"][0]["devices"], Json({"a", "b"}));
}

TEST(InfoTest, ArtNetListsNodesAndBroadcastAddresses) {
  EXPECT_EQ(ArtNetJson({{.node = {.ip = {10, 0, 0, 9},
                                  .bind_index = 1,
                                  .port_addresses = {0, 17}},
                         .last_seen = kNoon}},
                       {{.address = {10, 0, 0, 255}, .port = 6454}}),
            Json::parse(R"({"devices": [{"ip": "10.0.0.9", "bind_index": 1,
                                   "port_addresses": [0, 17],
                                   "last_seen": "2025-12-11T12:00:00+00:00"}],
                      "broadcast": ["10.0.0.255"]})"));
}

TEST(InfoTest, MetricsNestEachCounterAtItsPathTwice) {
  EXPECT_EQ(MetricsJson({{.path = {"outputs", "sacn", "applied"},
                          .since_start = 7,
                          .since_restart = 2},
                         {.path = {"frame_pool", "exhausted"},
                          .since_start = 0,
                          .since_restart = 0}}),
            config::Json::parse(R"({
              "since_start": {"outputs": {"sacn": {"applied": 7}},
                              "frame_pool": {"exhausted": 0}},
              "since_restart": {"outputs": {"sacn": {"applied": 2}},
                                "frame_pool": {"exhausted": 0}}})"));
}

}  // namespace
}  // namespace wsc_server

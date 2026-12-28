#include "src/app/info.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc_server/testing/fake_clock.h"
#include "src/app/info_schema.h"
#include "src/common/config_error.h"
#include "src/config/schema_check.h"
#include "src/shaping/range_locks.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_stream.h"

namespace wsc_server {
namespace {

using config::Json;

const absl::Time kNoon = absl::FromUnixSeconds(1765454400);  // 2025-12-11 12:00

// What `schema` does not say about `value`, one line each. The schemas are
// closed: a key without a description is in here too.
std::vector<std::string> Undescribed(const Json& schema, const Json& value) {
  std::vector<std::string> lines;
  for (const config::ValueError& e : config::CheckSchema(schema, value, "")) {
    lines.push_back(e.path + ": " + e.message);
  }
  return lines;
}

TEST(InfoTest, SessionsCarryTransportPeerAndStart) {
  const Json sessions =
      SessionsJson({{.transport = WsServer::SessionInfo::Transport::kWebRtc,
                     .peer = "10.0.0.5:51000",
                     .since = kNoon}});
  EXPECT_THAT(Undescribed(info_schema::Sessions(), sessions),
              testing::IsEmpty());
  EXPECT_EQ(sessions,
            Json::parse(R"([{"transport": "webrtc", "peer": "10.0.0.5:51000",
                             "since": "2025-12-11T12:00:00+00:00"}])"));
}

TEST(InfoTest, UsbDmxTableUsesStableNames) {
  usb_dmx::DeviceList table;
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
  EXPECT_THAT(Undescribed(info_schema::UsbDmx(), json), testing::IsEmpty());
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

// The entries of a DeviceTable that holds `devices`.
Json Entries(const std::vector<DeviceTable::Device>& devices) {
  DeviceTable table("test", {}, nullptr);
  table.Replace(devices);
  return table.Entries();
}

TEST(InfoTest, UsbDmxDevicesCountTheirOutputsAcrossDevices) {
  usb_dmx::DeviceList table;
  for (const char* serial : {"EN1", "EN2"}) {
    usb_dmx::DeviceEntry device;
    device.key = serial;
    device.id = {.vendor = 0x0403, .product = 0x6001};
    device.manufacturer = "FTDI";
    device.product = "DMX USB PRO";
    device.serial = serial;
    device.port_path = "/dev/ttyUSB0";
    device.kind = "enttec_pro";
    device.ports.resize(2);
    device.ports[0].number = static_cast<uint32_t>(2 * table.devices.size());
    device.ports[1].number = device.ports[0].number + 1;
    device.ports[1].port_id = 4;
    device.ports[1].universe = 7;
    device.ports[1].state = usb_dmx::PortState::kReady;
    table.devices.push_back(device);
  }
  const Json entries = Entries(UsbDmxDevices(table));
  EXPECT_THAT(Undescribed(info_schema::Dmx512(), {{"devices", entries}}),
              testing::IsEmpty());
  EXPECT_EQ(entries[1], Json::parse(R"({
      "protocol": "test", "id": "EN2", "name": "DMX USB PRO",
      "address": {"usb": "0403:6001", "port": "/dev/ttyUSB0",
                  "port_index": [2, 3]},
      "details": {"manufacturer": "FTDI", "serial": "EN2",
                  "kind": "enttec_pro", "state": "present",
                  "ports": [{"port_id": 0, "state": "unassigned"},
                            {"port_id": 4, "state": "ready",
                             "universe": 7}]}})"));
}

TEST(InfoTest, AMidiDeviceHasBothItsDirections) {
  const midi::Identity identity = {.manufacturer = {0, 0x20, 0x29},
                                   .family = 1,
                                   .model = 2,
                                   .version = {1, 2, 3, 4}};
  MidiPorts::Table outputs;
  outputs.devices = {
      {.id = "Desk@usb-1", .name = "Desk", .ports = {0}, .identity = identity},
      {.id = "Synth", .name = "Synth", .ports = {}}};
  MidiPorts::Table inputs;
  inputs.devices = {{.id = "Desk@usb-1", .name = "Desk", .ports = {3}}};
  const Json entries = Entries(MidiDevices(outputs, inputs));
  EXPECT_THAT(Undescribed(info_schema::Midi(), {{"devices", entries}}),
              testing::IsEmpty());
  EXPECT_EQ(entries, Json::parse(R"([
      {"protocol": "test", "id": "Desk@usb-1", "name": "Desk",
       "address": {"port_index": [0], "input_index": [3]},
       "details": {"output": true, "input": true, "manufacturer": "002029",
                   "family": 1, "model": 2, "version": "1.2.3.4"}},
      {"protocol": "test", "id": "Synth", "name": "Synth",
       "address": {"port_index": [], "input_index": []},
       "details": {"output": true, "input": false}}])"));
}

TEST(InfoTest, RdmListsDevicesByUid) {
  const Json rdm = RdmJson(
      {.manufacturer = 0x7FF0, .device = 0x12},
      {{.uid = {.manufacturer = 0x6574, .device = 1},
        .port = GatewayPort{.ip = {10, 0, 0, 5}, .port_address = 3},
        .last_seen = kNoon},
       {.uid = {.manufacturer = 0x6574, .device = 2},
        .port = UsbPort{.port_id = 4,
                        .usb_id = {.vendor = 0x0403, .product = 0x6001}},
        .last_seen = kNoon}},
      rdmnet::BrokerAddress{.ip = {10, 0, 0, 9}, .port = 8888});
  EXPECT_THAT(Undescribed(info_schema::Rdm(), rdm), testing::IsEmpty());
  EXPECT_EQ(rdm, Json::parse(R"({"uid": "7ff0:00000012",
                      "rdmnet_broker": "10.0.0.9:8888",
                      "devices": [
                        {"protocol": "rdm", "id": "6574:00000001",
                         "address": {"ip": "10.0.0.5", "port_address": 3},
                         "last_seen": "2025-12-11T12:00:00+00:00"},
                        {"protocol": "rdm", "id": "6574:00000002",
                         "address": {"usb_id": "0403:6001", "port_id": 4},
                         "last_seen": "2025-12-11T12:00:00+00:00"}]})"));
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

// The wall clock gets the right time once there is a network.
TEST(InfoTest, DatesFollowTheWallClock) {
  FakeClock clock;
  const WallTime wall(clock);
  const absl::Time event = clock.Now();
  const absl::Time date = wall.Of(event);
  EXPECT_NEAR(absl::ToDoubleSeconds(date - absl::Now()), 0, 5);
  clock.Advance(absl::Milliseconds(500));
  EXPECT_EQ(wall.Of(event), date);  // not set: reads the same
  // As if it had been set back by an hour.
  clock.Advance(absl::Hours(1));
  EXPECT_NEAR(absl::ToDoubleSeconds(date - wall.Of(event)), 3600, 5);
}

TEST(InfoTest, LocksListAndReleaseLockedRanges) {
  UniverseStreamConfig config;
  config.ranges[4] = {{.first = 10,
                       .last = 11,
                       .merge = ChannelRange::Merge::kExclusive,
                       .on_loss = RangeLoss::kSafeValue,
                       .safe_value = {0, 0}}};
  RangeLocks locks;
  config.locks = &locks;
  UniverseStream stream(
      config, {.output = "sacn", .where = "239.255.0.4:5568", .universe = 4});
  constexpr SourceId kSource{1};
  ASSERT_TRUE(stream.Apply(kSource, 100, 10, std::vector<uint8_t>{9, 9}).ok());
  ASSERT_EQ(stream.Remove(kSource), UniverseStream::Removal::kRemaining);

  config::LiveTree state;
  config::LiveNodes nodes(state);
  ASSERT_TRUE(RegisterLocks(nodes, "sacn", locks, [&stream](auto use) {
                const std::array<UniverseStream*, 1> streams = {&stream};
                use(streams);
              }).ok());
  constexpr std::string_view kKey = "4:10-11@239.255.0.4:5568";
  EXPECT_EQ(state.Get("/outputs/sacn/locks").value(),
            config::Json({{kKey,
                           {{"universe", 4},
                            {"first", 10},
                            {"last", 11},
                            {"on_loss", "safe_value"},
                            {"where", "239.255.0.4:5568"}}}}));

  EXPECT_EQ(
      config::ErrorCode(state.Patch("/outputs/sacn/locks", {{kKey, true}})),
      "validation_failed");
  ASSERT_TRUE(state.Patch("/outputs/sacn/locks", {{kKey, nullptr}}).ok());
  EXPECT_TRUE(stream.Locks().empty());
  EXPECT_TRUE(locks.All().empty());
  EXPECT_EQ(state.Get("/outputs/sacn/locks").value(), config::Json::object());
  // Idempotent: releasing it again changes nothing.
  EXPECT_TRUE(state.Patch("/outputs/sacn/locks", {{kKey, nullptr}}).ok());
}

TEST(InfoTest, HeldListsAndEndsTheStreamsWithoutASource) {
  UniverseStreamConfig config;
  config.ranges[4] = {{.first = 10,
                       .last = 11,
                       .merge = ChannelRange::Merge::kExclusive,
                       .on_loss = RangeLoss::kHold,
                       .safe_value = {}}};
  UniverseStream held(config,
                      {.output = "sacn", .where = "10.0.0.7", .universe = 1});
  UniverseStream fed(config,
                     {.output = "sacn", .where = "10.0.0.7", .universe = 2});
  UniverseStream locked(config,
                        {.output = "sacn", .where = "10.0.0.7", .universe = 4});
  constexpr SourceId kSource{1};
  for (UniverseStream* stream : {&held, &fed, &locked}) {
    ASSERT_TRUE(
        stream->Apply(kSource, 100, 10, std::vector<uint8_t>{9, 9}).ok());
  }
  held.Remove(kSource);
  locked.Remove(kSource);

  config::LiveTree state;
  config::LiveNodes nodes(state);
  ASSERT_TRUE(RegisterHeld(nodes, "sacn", [&](auto use) {
                const std::array<UniverseStream*, 3> streams = {&held, &fed,
                                                                &locked};
                use(streams);
              }).ok());
  EXPECT_EQ(
      state.Get("/outputs/sacn/held").value(),
      Json({{"1@10.0.0.7",
             {{"universe", 1}, {"where", "10.0.0.7"}, {"locked", false}}},
            {"4@10.0.0.7",
             {{"universe", 4}, {"where", "10.0.0.7"}, {"locked", true}}}}));

  ASSERT_TRUE(state
                  .Patch("/outputs/sacn/held",
                         {{"1@10.0.0.7", nullptr}, {"2@10.0.0.7", nullptr}})
                  .ok());
  EXPECT_TRUE(held.ended());
  EXPECT_FALSE(fed.ended());  // a source feeds it
  EXPECT_EQ(config::ErrorCode(
                state.Patch("/outputs/sacn/held", {{"4@10.0.0.7", nullptr}})),
            "validation_failed");
  EXPECT_FALSE(locked.ended());
}

}  // namespace
}  // namespace wsc_server

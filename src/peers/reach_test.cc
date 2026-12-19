#include "src/peers/reach.h"

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "nlohmann/json.hpp"
#include "src/outputs/local_networks.h"
#include "src/usb_dmx/api/device_table.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;
using Json = nlohmann::json;

constexpr usb_dmx::UsbId kEnttec = {.vendor = 0x0403, .product = 0x6001};
constexpr usb_dmx::UsbId kDmxKing = {.vendor = 0x16d0, .product = 0x0833};

// A packet for `protocol` to `address`, or to none; it views `address`.
wsc::Packet Packet(wsc::Protocol protocol, wsc::AddrType type,
                   std::span<const uint8_t> address, uint16_t universe = 1) {
  return {.header = {.flags = static_cast<uint16_t>(wsc::flags::kTransport |
                                                    wsc::flags::kGateway),
                     .id = 1},
          .transport = wsc::TransportDescriptor{.protocol = protocol,
                                                .iface = wsc::Iface::kUdp,
                                                .addr_type = type,
                                                .addr_data = address,
                                                .params = {}},
          .body = wsc::StreamChannels{
              .universe = universe, .start_channel = 1, .values = {}}};
}

Reach Server(std::string id, std::vector<std::string> outputs,
             std::vector<Dongle> dongles = {},
             std::vector<Ipv4Network> networks = {}) {
  return {.id = std::move(id),
          .port = 8080,
          .outputs = std::move(outputs),
          .networks = LocalNetworks(std::move(networks)),
          .dongles = std::move(dongles)};
}

TEST(ReachTest, ReadsWhatItWrites) {
  const Reach reach =
      Server("b", {"artnet", "sacn"}, {{.usb = kEnttec, .universes = {2, 3}}},
             {{.address = {10, 0, 0, 7}, .netmask = {255, 255, 255, 0}}});
  const Json json = ToJson(reach);
  EXPECT_EQ(json, Json::parse(R"({"id": "b", "port": 8080,
      "outputs": ["artnet", "sacn"],
      "networks": [{"address": "10.0.0.7", "netmask": "255.255.255.0"}],
      "dongles": [{"usb": "0403:6001", "universes": [2, 3]}]})"));
  const absl::StatusOr<Reach> read = ReachFromJson(json);
  ASSERT_TRUE(read.ok()) << read.status();
  EXPECT_EQ(ToJson(*read), json);
}

TEST(ReachTest, RefusesWhatIsNoPlacement) {
  for (const char* text :
       {R"([])", R"({"port": 8080})", R"({"id": "b"})",
        R"({"id": "b", "port": 70000})",
        R"({"id": "b", "port": 1, "networks": [{"address": "x"}]})",
        R"({"id": "b", "port": 1, "dongles": [{"usb": "0403"}]})",
        R"({"id": "b", "port": 1,
            "dongles": [{"usb": "0403:6001", "universes": [-1]}]})"}) {
    EXPECT_FALSE(ReachFromJson(Json::parse(text)).ok()) << text;
  }
}

TEST(ReachTest, ListsThePluggedInDevicesWithAUniverse) {
  const auto device =
      [](usb_dmx::UsbId id, usb_dmx::DeviceState state,
         const std::vector<std::optional<uint16_t>>& universes) {
        usb_dmx::DeviceEntry entry;
        entry.id = id;
        entry.state = state;
        for (const std::optional<uint16_t> universe : universes) {
          usb_dmx::DmxPortEntry port;
          port.universe = universe;
          entry.ports.push_back(port);
        }
        return entry;
      };
  usb_dmx::DeviceTable table;
  table.devices = {
      device(kEnttec, usb_dmx::DeviceState::kPresent, {2, std::nullopt}),
      device(kDmxKing, usb_dmx::DeviceState::kPresent, {std::nullopt}),
      device(kDmxKing, usb_dmx::DeviceState::kGone, {5})};
  const std::vector<Dongle> dongles = DonglesOf(table);
  ASSERT_EQ(dongles.size(), 1);
  EXPECT_EQ(dongles[0].usb, kEnttec);
  EXPECT_THAT(dongles[0].universes, ElementsAre(2));
}

TEST(ChooseTest, NetworkTargetsGoToThePeerWithTheLowestId) {
  const std::vector<Reach> peers = {Server("c", {"artnet"}),
                                    Server("b", {"artnet", "sacn"}),
                                    Server("a", {"sacn"})};
  const wsc::Packet artnet =
      Packet(wsc::Protocol::kArtNet, wsc::AddrType::kNone, {});
  EXPECT_THAT(Choose(artnet, false, peers), ElementsAre(1));
  EXPECT_THAT(Choose(artnet, true, peers), IsEmpty());
  const wsc::Packet sacn =
      Packet(wsc::Protocol::kSacn, wsc::AddrType::kNone, {});
  EXPECT_THAT(Choose(sacn, false, peers), ElementsAre(2));
  const wsc::Packet osc = Packet(wsc::Protocol::kOsc, wsc::AddrType::kNone, {});
  EXPECT_THAT(Choose(osc, false, peers), IsEmpty());
}

TEST(ChooseTest, UnicastGoesToAPeerThatSeesTheAddress) {
  const std::vector<Reach> peers = {
      Server("a", {"artnet"}, {},
             {{.address = {192, 168, 1, 2}, .netmask = {255, 255, 255, 0}}}),
      Server("b", {"artnet"}, {},
             {{.address = {10, 0, 0, 2}, .netmask = {255, 255, 255, 0}}})};
  constexpr std::array<uint8_t, 6> kNode = {10, 0, 0, 7, 0x19, 0x36};
  EXPECT_THAT(
      Choose(Packet(wsc::Protocol::kArtNet, wsc::AddrType::kIpv4, kNode), false,
             peers),
      ElementsAre(1));
  constexpr std::array<uint8_t, 6> kNowhere = {172, 16, 0, 7, 0x19, 0x36};
  EXPECT_THAT(
      Choose(Packet(wsc::Protocol::kArtNet, wsc::AddrType::kIpv4, kNowhere),
             false, peers),
      IsEmpty());
}

TEST(ChooseTest, UsbDmxGoesToEachPeerWithADeviceOnTheUniverse) {
  const std::vector<Reach> peers = {
      Server("a", {}, {{.usb = kEnttec, .universes = {2}}}),
      Server("b", {}, {{.usb = kDmxKing, .universes = {1, 2}}}),
      Server("c", {}, {{.usb = kEnttec, .universes = {3}}})};
  const wsc::Packet any =
      Packet(wsc::Protocol::kDmx512, wsc::AddrType::kNone, {}, 2);
  EXPECT_THAT(Choose(any, true, peers), ElementsAre(0, 1));
  constexpr std::array<uint8_t, 4> kEnttecAddress = {0x04, 0x03, 0x60, 0x01};
  EXPECT_THAT(Choose(Packet(wsc::Protocol::kDmx512, wsc::AddrType::kUsb,
                            kEnttecAddress, 2),
                     false, peers),
              ElementsAre(0));
  constexpr std::array<uint8_t, 1> kFirstPort = {0};
  EXPECT_THAT(Choose(Packet(wsc::Protocol::kDmx512, wsc::AddrType::kSerial,
                            kFirstPort, 2),
                     false, peers),
              IsEmpty());
}

TEST(ChooseTest, MidiStaysWithTheServerThatGetsIt) {
  const std::vector<Reach> peers = {Server("a", {"midi"})};
  constexpr std::array<uint8_t, 1> kPort = {0};
  EXPECT_THAT(
      Choose(Packet(wsc::Protocol::kMidi, wsc::AddrType::kSerial, kPort), false,
             peers),
      IsEmpty());
}

}  // namespace
}  // namespace wsc_server

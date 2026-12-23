#include "src/midi_ports/midi_ports.h"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/notification.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "src/midi_ports/midi_system.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;

constexpr std::array<uint8_t, 2> kMessage = {0xC0, 5};

// Which handles were sent to, and what the next sends return.
struct Log {
  std::vector<uint64_t> sent;
  absl::Status result;
};

class FakeOutput final : public MidiOutput {
 public:
  FakeOutput(uint64_t handle, Log& log) : handle_(handle), log_(log) {}
  absl::Status Send(std::span<const uint8_t> /*message*/) override {
    log_.sent.push_back(handle_);
    return log_.result;
  }

 private:
  uint64_t handle_;
  Log& log_;
};

class FakeSystem final : public MidiSystem {
 public:
  std::vector<MidiPortInfo> Outputs() override { return ports; }
  std::vector<MidiPortInfo> Inputs() override { return inputs; }
  absl::StatusOr<std::unique_ptr<MidiOutput>> OpenOutput(
      const MidiPortInfo& port) override {
    return std::make_unique<FakeOutput>(port.handle, log);
  }
  absl::StatusOr<std::unique_ptr<MidiInput>> OpenInput(
      const MidiPortInfo& /*port*/, MidiInput::OnMessage on_message) override {
    receive = std::move(on_message);
    return std::make_unique<MidiInput>();
  }

  std::vector<MidiPortInfo> ports;
  std::vector<MidiPortInfo> inputs;
  MidiInput::OnMessage receive;  // of the input opened last
  Log log;
};

std::optional<wsc::ErrorCode> Code(const absl::Status& status) {
  return wsc::GetErrorCode(status);
}

TEST(MidiPortsTest, APortKeepsItsNumberWhileItIsAway) {
  FakeSystem system;
  MidiPorts ports({{0, "Synth"}, {7, "Desk"}});
  ports.Scan(system);
  EXPECT_EQ(Code(ports.Check(0)), wsc::ErrorCode::kNoRoute);  // unplugged
  EXPECT_EQ(Code(ports.Check(1)), wsc::ErrorCode::kNoRoute);  // not configured

  system.ports = {{.handle = 1, .name = "Desk", .location = ""}};
  ports.Scan(system);
  EXPECT_TRUE(ports.Send(7, kMessage).ok());
  EXPECT_EQ(Code(ports.Send(0, kMessage)), wsc::ErrorCode::kNoRoute);
  system.ports.insert(system.ports.begin(),
                      {.handle = 2, .name = "Synth", .location = ""});
  ports.Scan(system);
  EXPECT_TRUE(ports.Send(0, kMessage).ok());
  EXPECT_TRUE(ports.Send(7, kMessage).ok());
  EXPECT_THAT(system.log.sent, ElementsAre(1, 2, 1));

  system.ports.clear();
  ports.Scan(system);
  EXPECT_EQ(Code(ports.Check(7)), wsc::ErrorCode::kNoRoute);
  EXPECT_FALSE(ports.Outputs().ports.at(7).online);
  EXPECT_EQ(ports.Outputs().ports.at(7).name, "Desk");
}

TEST(MidiPortsTest, OpensAReplacedOrBrokenPortAgain) {
  FakeSystem system;
  system.ports = {{.handle = 1, .name = "Desk", .location = ""}};
  MidiPorts ports({{0, "Desk"}});
  ports.Scan(system);
  // Out and in again between two scans.
  system.ports[0].handle = 2;
  ports.Scan(system);
  EXPECT_TRUE(ports.Send(0, kMessage).ok());

  system.log.result = absl::UnavailableError("dead");
  EXPECT_FALSE(ports.Send(0, kMessage).ok());
  EXPECT_EQ(Code(ports.Check(0)), wsc::ErrorCode::kNoRoute);
  system.log.result = absl::OkStatus();
  ports.Scan(system);
  EXPECT_TRUE(ports.Send(0, kMessage).ok());
  EXPECT_THAT(system.log.sent, ElementsAre(2, 2, 2));
}

TEST(MidiPortsTest, TellsDevicesOfTheSameNameApartByLocation) {
  FakeSystem system;
  system.ports = {{.handle = 1, .name = "UM-ONE", .location = "usb-1"},
                  {.handle = 2, .name = "UM-ONE", .location = "usb-2"}};
  MidiPorts ports({{0, "UM-ONE@usb-2"}, {1, "UM-ONE@usb-1"}});
  ports.Scan(system);
  EXPECT_TRUE(ports.Send(0, kMessage).ok());
  EXPECT_TRUE(ports.Send(1, kMessage).ok());
  EXPECT_THAT(system.log.sent, ElementsAre(2, 1));
  const std::vector<MidiPorts::Device> devices = ports.Outputs().devices;
  ASSERT_EQ(devices.size(), 2u);
  EXPECT_EQ(devices[0].id, "UM-ONE@usb-1");
  EXPECT_EQ(devices[0].name, "UM-ONE");
  EXPECT_THAT(devices[0].ports, ElementsAre(1));
}

TEST(MidiPortsTest, InputsHaveNumbersOfTheirOwn) {
  FakeSystem system;
  std::vector<uint8_t> received;
  MidiPorts ports({{0, "Synth"}}, {{3, "Desk"}},
                  [&received](uint8_t port, std::span<const uint8_t> message) {
                    received = {message.begin(), message.end()};
                    received.push_back(port);
                  });
  ports.Scan(system);
  EXPECT_FALSE(ports.Inputs().ports.at(3).online);
  system.inputs = {{.handle = 1, .name = "Desk", .location = ""}};
  ports.Scan(system);
  EXPECT_TRUE(ports.Inputs().ports.at(3).online);
  EXPECT_THAT(ports.Inputs().devices.at(0).ports, ElementsAre(3));
  EXPECT_THAT(ports.Outputs().devices, IsEmpty());
  ASSERT_TRUE(system.receive);
  system.receive(kMessage);
  EXPECT_THAT(received, ElementsAre(0xC0, 5, 3));
}

TEST(MidiPortsTest, AsksADeviceWithBothDirectionsWhoItIs) {
  FakeSystem system;
  int passed_on = 0;
  MidiPorts ports(
      {{0, "Desk"}, {1, "Synth"}}, {{3, "Desk"}},
      [&passed_on](uint8_t, auto) { ++passed_on; },
      /*identify=*/true);
  system.ports = {{.handle = 1, .name = "Desk", .location = "usb-1"},
                  {.handle = 2, .name = "Synth", .location = ""}};
  ports.Scan(system);
  EXPECT_THAT(system.log.sent, IsEmpty());  // nowhere to hear an answer

  system.inputs = {{.handle = 5, .name = "Desk", .location = "usb-1"}};
  ports.Scan(system);
  ports.Scan(system);
  EXPECT_THAT(system.log.sent, ElementsAre(1));  // once
  EXPECT_EQ(ports.Outputs().devices[0].identity, std::nullopt);

  constexpr std::array<uint8_t, 15> kReply = {0xF0, 0x7E, 0, 6, 2, 0x43, 1,   0,
                                              2,    0,    1, 2, 3, 4,    0xF7};
  system.receive(kReply);
  EXPECT_EQ(passed_on, 1);
  ports.Scan(system);
  EXPECT_THAT(ports.Outputs()
                  .devices[0]
                  .identity.value_or(midi::Identity{})
                  .manufacturer,
              ElementsAre(0x43));
  EXPECT_TRUE(ports.Inputs().devices[0].identity.has_value());
  EXPECT_FALSE(ports.Outputs().devices[1].identity.has_value());

  // Another device may be in the socket now.
  system.ports[0].handle = 7;
  ports.Scan(system);
  EXPECT_THAT(system.log.sent, ElementsAre(1, 7));
  EXPECT_FALSE(ports.Outputs().devices[0].identity.has_value());
}

TEST(MidiPortsTest, ScansOnItsOwnThreadUntilDestroyed) {
  Log log;
  absl::Notification made;
  const absl::Time begin = absl::Now();
  {
    MidiPorts ports({{0, "Desk"}});
    ports.Start([&]() -> absl::StatusOr<std::unique_ptr<MidiSystem>> {
      auto system = std::make_unique<FakeSystem>();
      system->ports = {{.handle = 1, .name = "Desk", .location = ""}};
      made.Notify();
      return system;
    });
    made.WaitForNotification();
    while (!ports.Check(0).ok() && absl::Now() - begin < absl::Seconds(10)) {
      absl::SleepFor(absl::Milliseconds(1));
    }
    EXPECT_TRUE(ports.Check(0).ok());
  }
  EXPECT_LT(absl::Now() - begin, absl::Milliseconds(900));  // no full wait
}

TEST(MidiPortsTest, StaysEmptyWithoutMidi) {
  absl::Notification asked;
  MidiPorts ports({{0, "Desk"}});
  ports.Start([&]() -> absl::StatusOr<std::unique_ptr<MidiSystem>> {
    asked.Notify();
    return absl::UnavailableError("no ALSA");
  });
  asked.WaitForNotification();
  EXPECT_EQ(Code(ports.Check(0)), wsc::ErrorCode::kNoRoute);
  EXPECT_THAT(ports.Outputs().devices, IsEmpty());
}

TEST(MidiPortsTest, TriesAgainUntilThereIsMidi) {
  absl::Notification made;
  int asked = 0;
  MidiPorts ports({{0, "Desk"}});
  ports.Start(
      [&]() -> absl::StatusOr<std::unique_ptr<MidiSystem>> {
        if (++asked < 3) return absl::UnavailableError("no ALSA");
        made.Notify();
        return std::make_unique<FakeSystem>();
      },
      nullptr, absl::Milliseconds(1));
  EXPECT_TRUE(made.WaitForNotificationWithTimeout(absl::Seconds(10)));
}

}  // namespace
}  // namespace wsc_server

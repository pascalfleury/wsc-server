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
  absl::StatusOr<std::unique_ptr<MidiOutput>> Open(
      const MidiPortInfo& port) override {
    return std::make_unique<FakeOutput>(port.handle, log);
  }

  std::vector<MidiPortInfo> ports;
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
  EXPECT_FALSE(ports.Ports().at(7).online);
  EXPECT_EQ(ports.Ports().at(7).name, "Desk");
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
  const std::vector<MidiPorts::Device> devices = ports.Devices();
  ASSERT_EQ(devices.size(), 2u);
  EXPECT_EQ(devices[0].id, "UM-ONE@usb-1");
  EXPECT_EQ(devices[0].name, "UM-ONE");
  EXPECT_THAT(devices[0].ports, ElementsAre(1));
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
  EXPECT_THAT(ports.Devices(), IsEmpty());
}

}  // namespace
}  // namespace wsc_server

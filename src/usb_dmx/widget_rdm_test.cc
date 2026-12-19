#include "src/usb_dmx/widget_rdm.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/rdm/rdm.h"
#include "src/usb_dmx/port_driver.h"
#include "src/usb_dmx/probe.h"
#include "src/usb_dmx/widget.h"
#include "testing/fake_rdm_widget.h"
#include "testing/fake_serial_port.h"

namespace wsc_server::usb_dmx {
namespace {

using ::testing::ElementsAre;
using ::testing::Optional;
using ::testing::Pair;
using ::testing::SizeIs;

constexpr rdm::Uid kServer = {.manufacturer = 0x7FF0, .device = 1};
constexpr rdm::Uid kDevice = {.manufacturer = 0x6574, .device = 1};
constexpr rdm::Uid kOther = {.manufacturer = 0x7574, .device = 2};
constexpr std::array<uint8_t, 2> kSlots = {10, 20};

std::vector<uint8_t> Get(const rdm::Uid& device) {
  return rdm::Encode({.source = kServer,
                      .destination = device,
                      .transaction = 7,
                      .pid = 0x0060,
                      .data = {}})
      .value();
}

// The whole driver: RDM shares the widget with its DMX output.
class WidgetRdmTest : public ::testing::Test {
 protected:
  void Start(DeviceShape shape) {
    line_->ReplyWith(
        [this](std::span<const uint8_t> bytes) { return (*widget_)(bytes); });
    driver_ = std::make_unique<PortDriver>(
        std::move(shape), std::make_unique<FakeSerialPort>(line_),
        [](const absl::Status& status) { ADD_FAILURE() << status; },
        RdmHooks{.controller = kServer,
                 .on_message =
                     [this](size_t output, std::vector<uint8_t> message) {
                       const absl::MutexLock lock(mu_);
                       messages_.emplace_back(output, std::move(message));
                     },
                 .on_devices =
                     [this](size_t output, std::vector<rdm::Uid> devices) {
                       const absl::MutexLock lock(mu_);
                       devices_[output] = std::move(devices);
                     }});
  }
  bool AwaitDevices(size_t output, size_t count) {
    const absl::MutexLock lock(mu_);
    const auto found = [&]() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mu_) {
      return devices_[output] && devices_[output]->size() == count;
    };
    return mu_.AwaitWithTimeout(absl::Condition(&found), absl::Seconds(5));
  }
  // The answer to a GET, as its output and data.
  std::optional<std::pair<size_t, std::vector<uint8_t>>> AwaitAnswer() {
    const absl::MutexLock lock(mu_);
    const auto found = [&]() ABSL_EXCLUSIVE_LOCKS_REQUIRED(mu_) {
      return !messages_.empty();
    };
    if (!mu_.AwaitWithTimeout(absl::Condition(&found), absl::Seconds(5))) {
      return std::nullopt;
    }
    const auto response = rdm::DecodeResponse(messages_[0].second);
    if (!response.ok()) return std::nullopt;
    return std::pair{
        messages_[0].first,
        std::vector<uint8_t>(response->data.begin(), response->data.end())};
  }
  [[nodiscard]] std::vector<uint8_t> WrittenLabels() const {
    std::vector<uint8_t> labels;
    for (const SerialEvent& event : line_->events()) {
      if (event.kind == SerialEvent::Kind::kWrite) {
        labels.push_back(event.bytes[1]);
      }
    }
    return labels;
  }

  std::shared_ptr<FakeSerialLine> line_ = std::make_shared<FakeSerialLine>();
  absl::Mutex mu_;
  std::vector<std::pair<size_t, std::vector<uint8_t>>> messages_
      ABSL_GUARDED_BY(mu_);
  std::array<std::optional<std::vector<rdm::Uid>>, 2> devices_
      ABSL_GUARDED_BY(mu_);
  std::unique_ptr<FakeRdmWidget> widget_;
  std::unique_ptr<PortDriver> driver_;  // last: its thread uses the rest
};

// A request nobody answers holds the widget, and so the DMX output, for the
// answer timeout; a site that measured its widgets can shorten it.
TEST(WidgetRdmTimeoutTest, WaitsForAnAnswerAsLongAsConfigured) {
  const auto line = std::make_shared<FakeSerialLine>();
  FakeSerialPort port(line);
  RdmHooks hooks{.controller = kServer,
                 .on_message = [](size_t, const std::vector<uint8_t>&) {},
                 .on_devices = [](size_t, const std::vector<rdm::Uid>&) {},
                 .answer_timeout = std::chrono::milliseconds(10)};
  const DeviceShape shape = DefaultShape(WidgetKind::kEnttecPro);  // held
  WidgetRdm rdm(port, shape, hooks);
  const absl::Time start = absl::Now();
  EXPECT_TRUE(rdm.Request(0, Get(kDevice)).ok());
  const absl::Duration waited = absl::Now() - start;
  EXPECT_GE(waited, absl::Milliseconds(10));
  EXPECT_LT(waited, absl::Milliseconds(90));
}

TEST_F(WidgetRdmTest, FindsDevicesAndCarriesAGet) {
  for (const uint16_t firmware : {uint16_t{0x0204}, uint16_t{0x040F}}) {
    widget_ = std::make_unique<FakeRdmWidget>(firmware);
    widget_->WithLine(0, [](rdm::FakeRdmLine& line) {
      line.devices = {{kDevice, {}}, {kOther, {}}};
    });
    Start(DefaultShape(WidgetKind::kEnttecPro));
    EXPECT_TRUE(AwaitDevices(0, 2)) << firmware;
    driver_->SendRdm(0, Get(kOther));
    const auto answer = AwaitAnswer();
    EXPECT_THAT(answer, Optional(Pair(0, ElementsAre(0x00, 0x60)))) << firmware;
    driver_.reset();
    const absl::MutexLock lock(mu_);
    messages_.clear();
    devices_ = {};
  }
}

TEST_F(WidgetRdmTest, StartsDmxAgainAfterEachExchange) {
  widget_ = std::make_unique<FakeRdmWidget>(0x0204);
  widget_->WithLine(0, [](rdm::FakeRdmLine& line) {
    line.devices = {{kDevice, {}}, {kOther, {}}};
  });
  Start(DefaultShape(WidgetKind::kEnttecPro));
  driver_->Send(0, kSlots);
  ASSERT_TRUE(AwaitDevices(0, 2));
  driver_.reset();
  const std::vector<uint8_t> labels = WrittenLabels();
  bool playing = false;
  for (size_t i = 0; i < labels.size(); ++i) {
    if (labels[i] == 0x06) {
      playing = true;
    } else if (playing) {
      ASSERT_LT(i + 1, labels.size());
      EXPECT_EQ(labels[i + 1], 0x06) << i;
    }
  }
  EXPECT_TRUE(playing);
}

// Also after a first search that took a while, as it does beside DMX.
TEST_F(WidgetRdmTest, ANewDeviceShowsUpWithinSeconds) {
  widget_ = std::make_unique<FakeRdmWidget>(0x0204);
  widget_->WithLine(0, [](rdm::FakeRdmLine& line) {
    line.devices = {{kDevice, {}}, {kOther, {}}};
  });
  Start(DefaultShape(WidgetKind::kEnttecPro));
  driver_->Send(0, kSlots);
  ASSERT_TRUE(AwaitDevices(0, 2));
  widget_->WithLine(0, [](rdm::FakeRdmLine& line) {
    line.devices[{.manufacturer = 0x1111, .device = 3}] = {};
  });
  EXPECT_TRUE(AwaitDevices(0, 3));
}

TEST_F(WidgetRdmTest, TheMk2HasRdmOnBothPorts) {
  widget_ = std::make_unique<FakeRdmWidget>(0x040F);
  widget_->WithLine(0,
                    [](rdm::FakeRdmLine& line) { line.devices[kDevice] = {}; });
  widget_->WithLine(1,
                    [](rdm::FakeRdmLine& line) { line.devices[kOther] = {}; });
  Start(DefaultShape(WidgetKind::kEnttecProMk2));
  ASSERT_TRUE(AwaitDevices(0, 1));
  ASSERT_TRUE(AwaitDevices(1, 1));
  {
    const absl::MutexLock lock(mu_);
    EXPECT_EQ(devices_[0], std::vector{kDevice});
    EXPECT_EQ(devices_[1], std::vector{kOther});
  }
  driver_->SendRdm(1, Get(kOther));
  const auto answer = AwaitAnswer();
  EXPECT_THAT(answer, Optional(Pair(1, testing::_)));
}

TEST_F(WidgetRdmTest, FirmwareWithoutRdmGetsOnlyDmx) {
  widget_ = std::make_unique<FakeRdmWidget>(0x012C);
  Start(DefaultShape(WidgetKind::kEnttecPro));
  driver_->SendRdm(0, Get(kDevice));
  driver_->Send(0, kSlots);
  ASSERT_TRUE(line_->AwaitEvents(4));
  absl::SleepFor(absl::Milliseconds(50));
  EXPECT_THAT(WrittenLabels(), ElementsAre(0x03, 0x06));
}

TEST_F(WidgetRdmTest, ADmxKingWithRdmNeedsNoFirmwareVersion) {
  widget_ = std::make_unique<FakeRdmWidget>(0x012C);
  widget_->WithLine(0,
                    [](rdm::FakeRdmLine& line) { line.devices[kDevice] = {}; });
  Start(ShapeAfterProbe(
      {.kind = WidgetKind::kEnttecPro, .confidence = Confidence::kNeedsProbe},
      DmxKingInfo{
          .device_id = 4, .device_name = "ultraDMX RDM Pro", .outputs = {}}));
  EXPECT_TRUE(AwaitDevices(0, 1));
}

}  // namespace
}  // namespace wsc_server::usb_dmx

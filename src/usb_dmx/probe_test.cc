#include "src/usb_dmx/probe.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/usb_dmx/catalog.h"
#include "src/usb_dmx/widget.h"
#include "testing/fake_serial_port.h"

namespace wsc_server::usb_dmx {
namespace {

using ::testing::ElementsAre;

std::vector<uint8_t> Request(uint8_t label) {
  return {0x7E, label, 0x00, 0x00, 0xE7};
}

std::vector<uint8_t> Reply(uint8_t label, std::vector<uint8_t> data) {
  std::vector<uint8_t> message = {0x7E, label,
                                  static_cast<uint8_t>(data.size()), 0x00};
  message.insert(message.end(), data.begin(), data.end());
  message.push_back(0xE7);
  return message;
}

class ProbeTest : public testing::Test {
 protected:
  void AnswerAsDmxKing(uint16_t device_id) {
    line_->ReplyTo(Request(0x4D), Reply(0x4D, {0x6B, 0x6A, 'D', 'M', 'X'}));
    line_->ReplyTo(Request(0x4E),
                   Reply(0x4E, {static_cast<uint8_t>(device_id), 0x00, 'u'}));
  }

  std::shared_ptr<FakeSerialLine> line_ = std::make_shared<FakeSerialLine>();
  FakeSerialPort port_{line_};
};

TEST_F(ProbeTest, AnUltraDmxMaxReportsItsOutputs) {
  AnswerAsDmxKing(0x0009);
  line_->ReplyTo(Request(0x63), Reply(0x63, {4}));
  // Port 3 is an input; a reply of another label comes first.
  line_->ReplyTo(Request(0x71), [] {
    std::vector<uint8_t> bytes = Reply(0x05, {0, 1, 2});
    const std::vector<uint8_t> masks = Reply(0x71, {0b0100, 0, 0, 0});
    bytes.insert(bytes.end(), masks.begin(), masks.end());
    return bytes;
  }());
  const std::optional<DmxKingInfo> info = ProbeDmxKing(port_);
  if (!info) FAIL() << "no DMXKing answer";
  EXPECT_EQ(info->device_id, 9);
  EXPECT_THAT(info->outputs, ElementsAre(0, 1, 3));
  EXPECT_EQ(line_->settings().baud, 250'000u);

  const Classification max{.kind = WidgetKind::kDmxKingUltra,
                           .confidence = Confidence::kNeedsProbe};
  EXPECT_EQ(ShapeAfterProbe(max, info),
            (DeviceShape{WidgetKind::kDmxKingUltra, {0, 1, 3}}));
  EXPECT_EQ(ShapeAfterProbe(max, std::nullopt),
            (DeviceShape{WidgetKind::kDmxKingUltra, {}}));
}

TEST_F(ProbeTest, AnUltraDmxProIsDmxKingDevice2WithTwoOutputs) {
  AnswerAsDmxKing(0x0002);
  const std::optional<DmxKingInfo> info = ProbeDmxKing(port_);
  ASSERT_TRUE(info.has_value());
  const Classification pro{.kind = WidgetKind::kEnttecPro,
                           .confidence = Confidence::kNeedsProbe};
  EXPECT_EQ(ShapeAfterProbe(pro, info),
            (DeviceShape{WidgetKind::kDmxKingUltra, {0, 1}}));
}

TEST_F(ProbeTest, OtherDmxKingDevicesAndSilentOnesAreEnttecPros) {
  AnswerAsDmxKing(0x0003);  // ultraDMX Micro
  const Classification pro{.kind = WidgetKind::kEnttecPro,
                           .confidence = Confidence::kNeedsProbe};
  EXPECT_EQ(ShapeAfterProbe(pro, ProbeDmxKing(port_)),
            (DeviceShape{WidgetKind::kEnttecPro, {0}}));

  FakeSerialPort silent(std::make_shared<FakeSerialLine>());
  EXPECT_FALSE(ProbeDmxKing(silent).has_value());
  EXPECT_EQ(ShapeAfterProbe(pro, std::nullopt),
            (DeviceShape{WidgetKind::kEnttecPro, {0}}));
}

TEST_F(ProbeTest, AnotherManufacturerOrATruncatedReplyIsNotADmxKing) {
  line_->ReplyTo(Request(0x4D), Reply(0x4D, {0x12, 0x34, 'X'}));
  EXPECT_FALSE(ProbeDmxKing(port_).has_value());

  auto truncated = std::make_shared<FakeSerialLine>();
  truncated->ReplyTo(Request(0x4D), {0x7E, 0x4D, 0x05, 0x00, 0x6B, 0x6A});
  FakeSerialPort port(truncated);
  EXPECT_FALSE(ProbeDmxKing(port).has_value());
}

TEST(DefaultShapeTest, OneOutputPerDefaultPort) {
  EXPECT_EQ(DefaultShape(WidgetKind::kEnttecProMk2),
            (DeviceShape{WidgetKind::kEnttecProMk2, {0, 1}}));
  EXPECT_EQ(DefaultShape(WidgetKind::kOpenDmx),
            (DeviceShape{WidgetKind::kOpenDmx, {0}}));
}

}  // namespace
}  // namespace wsc_server::usb_dmx

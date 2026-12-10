#include "src/usb_dmx/catalog.h"

#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>

#include "gtest/gtest.h"
#include "src/usb_dmx/api/usb_id.h"
#include "src/usb_dmx/device_key.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server::usb_dmx {
namespace {

KeyedDevice Device(UsbId id, std::string product = "",
                   std::string key = "key") {
  KeyedDevice device;
  device.info.id = id;
  device.info.product = std::move(product);
  device.key = std::move(key);
  return device;
}

std::optional<Classification> Of(UsbId id, std::string product = "") {
  return Classify(Device(id, std::move(product)), {});
}

constexpr Classification Identified(WidgetKind kind) {
  return {.kind = kind, .confidence = Confidence::kIdentified};
}

TEST(ClassifyTest, ProductNames) {
  EXPECT_EQ(Of({0x0403, 0x6001}, "DMX USB PRO Mk2"),
            Identified(WidgetKind::kEnttecProMk2));
  EXPECT_EQ(Of({0x0403, 0x6001}, "DMX USB PRO"),
            (Classification{WidgetKind::kEnttecPro, Confidence::kNeedsProbe}));
  EXPECT_EQ(Of({0x0403, 0x6001}, "ultraDMX Micro"),
            (Classification{WidgetKind::kEnttecPro, Confidence::kNeedsProbe}));
  EXPECT_EQ(Of({0x0403, 0x6001}, "DMXIS"), Identified(WidgetKind::kDmxis));
  EXPECT_EQ(Of({0x0403, 0x6001}, "USB-DMX512 CONVERTER"),
            Identified(WidgetKind::kVince));
}

TEST(ClassifyTest, UsbIds) {
  EXPECT_EQ(
      Of({0x1FC9, 0x0094}, "ultraDMX MAX"),
      (Classification{WidgetKind::kDmxKingUltra, Confidence::kNeedsProbe}));
  EXPECT_EQ(Of({0x0403, 0xC850}), Identified(WidgetKind::kDmx4All));
  EXPECT_EQ(Of({0x03EB, 0x2018}), Identified(WidgetKind::kNanoDmx));
  EXPECT_EQ(Of({0x04D8, 0xFA63}), Identified(WidgetKind::kEurolite));
  EXPECT_EQ(Of({0x03EB, 0x8888}), Identified(WidgetKind::kUdmx));
  EXPECT_EQ(Of({0x0CE1, 0x0013}), Identified(WidgetKind::kPeperoni));
}

TEST(ClassifyTest, AGenericFtdiChipIsOnlyAnOpenDmxCandidate) {
  for (const uint16_t product :
       std::initializer_list<uint16_t>{0x6001, 0x6010, 0x6011}) {
    EXPECT_EQ(Of({0x0403, product}, "FT232R USB UART"),
              (Classification{WidgetKind::kOpenDmx, Confidence::kCandidate}));
  }
}

TEST(ClassifyTest, ObdevsSharedIdIsUdmxOnlyByName) {
  EXPECT_EQ(Of({0x16C0, 0x05DC}, "uDMX"), Identified(WidgetKind::kUdmx));
  EXPECT_FALSE(Of({0x16C0, 0x05DC}, "USBasp").has_value());
}

TEST(ClassifyTest, NoRuleMatches) {
  EXPECT_FALSE(Of({0x1A86, 0x7523}, "USB Serial").has_value());  // CH340
  EXPECT_FALSE(Of({0x0CE1, 0x0005}).has_value());  // not every Peperoni PID
}

TEST(ClassifyTest, TheOperatorsKindBeatsEveryRule) {
  const KindOverrides overrides = {{"mine", WidgetKind::kOpenDmx}};
  EXPECT_EQ(
      Classify(Device({0x0403, 0x6001}, "DMX USB PRO", "mine"), overrides),
      Identified(WidgetKind::kOpenDmx));
  EXPECT_EQ(Classify(Device({0x1A86, 0x7523}, "", "mine"), overrides),
            Identified(WidgetKind::kOpenDmx));
  const std::optional<Classification> other = Classify(
      Device({.vendor = 0x0403, .product = 0x6001}, "DMX USB PRO", "other"),
      overrides);
  if (!other) FAIL() << "not classified";
  EXPECT_EQ(other->kind, WidgetKind::kEnttecPro);
}

}  // namespace
}  // namespace wsc_server::usb_dmx

// Detection rules after QLC+'s DMXUSBWidget::widgets(), udmx and peperoni
// plugins (Apache-2.0), reimplemented as a table.
#include "src/usb_dmx/catalog.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>

#include "absl/strings/ascii.h"
#include "absl/strings/match.h"
#include "src/usb_dmx/api/usb_id.h"
#include "src/usb_dmx/usb_ids.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server::usb_dmx {
namespace {

struct Rule {
  std::optional<UsbId> id;        // matches this vendor and product
  std::string_view product_part;  // the upper-case product string contains it
  WidgetKind kind;
  Confidence confidence;
};

constexpr Confidence kIdentified = Confidence::kIdentified;
constexpr Confidence kNeedsProbe = Confidence::kNeedsProbe;
constexpr Confidence kCandidate = Confidence::kCandidate;

// Tried in order; the first match wins. Rule 1 (overrides) runs before.
constexpr auto kRules = std::to_array<Rule>({
    {.id = std::nullopt,
     .product_part = "PRO MK2",
     .kind = WidgetKind::kEnttecProMk2,
     .confidence = kIdentified},
    {.id = ids::kDmxKingMax,
     .product_part = "",
     .kind = WidgetKind::kDmxKingUltra,
     .confidence = kNeedsProbe},
    {.id = std::nullopt,
     .product_part = "DMX USB PRO",
     .kind = WidgetKind::kEnttecPro,
     .confidence = kNeedsProbe},
    {.id = std::nullopt,
     .product_part = "ULTRADMX",
     .kind = WidgetKind::kEnttecPro,
     .confidence = kNeedsProbe},
    {.id = std::nullopt,
     .product_part = "DMXIS",
     .kind = WidgetKind::kDmxis,
     .confidence = kIdentified},
    {.id = std::nullopt,
     .product_part = "USB-DMX512 CONVERTER",
     .kind = WidgetKind::kVince,
     .confidence = kIdentified},
    {.id = ids::kDmx4All,
     .product_part = "",
     .kind = WidgetKind::kDmx4All,
     .confidence = kIdentified},
    {.id = ids::kNanoDmx,
     .product_part = "",
     .kind = WidgetKind::kNanoDmx,
     .confidence = kIdentified},
    {.id = ids::kEurolite,
     .product_part = "",
     .kind = WidgetKind::kEurolite,
     .confidence = kIdentified},
    // obdev's PID is shared by many hobby devices: the name decides.
    {.id = ids::kUdmxShared,
     .product_part = "UDMX",
     .kind = WidgetKind::kUdmx,
     .confidence = kIdentified},
    {.id = ids::kUdmxAtmel,
     .product_part = "",
     .kind = WidgetKind::kUdmx,
     .confidence = kIdentified},
    {.id = UsbId{.vendor = ids::kPeperoni, .product = 0x0001},
     .product_part = "",
     .kind = WidgetKind::kPeperoni,
     .confidence = kIdentified},
    {.id = UsbId{.vendor = ids::kPeperoni, .product = 0x0002},
     .product_part = "",
     .kind = WidgetKind::kPeperoni,
     .confidence = kIdentified},
    {.id = UsbId{.vendor = ids::kPeperoni, .product = 0x0003},
     .product_part = "",
     .kind = WidgetKind::kPeperoni,
     .confidence = kIdentified},
    {.id = UsbId{.vendor = ids::kPeperoni, .product = 0x0004},
     .product_part = "",
     .kind = WidgetKind::kPeperoni,
     .confidence = kIdentified},
    {.id = UsbId{.vendor = ids::kPeperoni, .product = 0x0008},
     .product_part = "",
     .kind = WidgetKind::kPeperoni,
     .confidence = kIdentified},
    {.id = UsbId{.vendor = ids::kPeperoni, .product = 0x0013},
     .product_part = "",
     .kind = WidgetKind::kPeperoni,
     .confidence = kIdentified},
    {.id = ids::kFt232,
     .product_part = "",
     .kind = WidgetKind::kOpenDmx,
     .confidence = kCandidate},
    {.id = ids::kFt2232,
     .product_part = "",
     .kind = WidgetKind::kOpenDmx,
     .confidence = kCandidate},
    {.id = ids::kFt4232,
     .product_part = "",
     .kind = WidgetKind::kOpenDmx,
     .confidence = kCandidate},
});

bool Matches(const Rule& rule, const UsbDeviceInfo& info,
             std::string_view product) {
  if (rule.id && *rule.id != info.id) return false;
  return rule.product_part.empty() ||
         absl::StrContains(product, rule.product_part);
}

}  // namespace

std::optional<Classification> Classify(const KeyedDevice& device,
                                       const KindOverrides& overrides) {
  if (const auto it = overrides.find(device.key); it != overrides.end()) {
    return Classification{.kind = it->second,
                          .confidence = Confidence::kIdentified};
  }
  const std::string product = absl::AsciiStrToUpper(device.info.product);
  for (const Rule& rule : kRules) {
    if (Matches(rule, device.info, product)) {
      return Classification{.kind = rule.kind, .confidence = rule.confidence};
    }
  }
  return std::nullopt;
}

}  // namespace wsc_server::usb_dmx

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
    {std::nullopt, "PRO MK2", WidgetKind::kEnttecProMk2, kIdentified},
    {ids::kDmxKingMax, "", WidgetKind::kDmxKingUltra, kNeedsProbe},
    {std::nullopt, "DMX USB PRO", WidgetKind::kEnttecPro, kNeedsProbe},
    {std::nullopt, "ULTRADMX", WidgetKind::kEnttecPro, kNeedsProbe},
    {std::nullopt, "DMXIS", WidgetKind::kDmxis, kIdentified},
    {std::nullopt, "USB-DMX512 CONVERTER", WidgetKind::kVince, kIdentified},
    {ids::kDmx4All, "", WidgetKind::kDmx4All, kIdentified},
    {ids::kNanoDmx, "", WidgetKind::kNanoDmx, kIdentified},
    {ids::kEurolite, "", WidgetKind::kEurolite, kIdentified},
    // obdev's PID is shared by many hobby devices: the name decides.
    {ids::kUdmxShared, "UDMX", WidgetKind::kUdmx, kIdentified},
    {ids::kUdmxAtmel, "", WidgetKind::kUdmx, kIdentified},
    {UsbId{ids::kPeperoni, 0x0001}, "", WidgetKind::kPeperoni, kIdentified},
    {UsbId{ids::kPeperoni, 0x0002}, "", WidgetKind::kPeperoni, kIdentified},
    {UsbId{ids::kPeperoni, 0x0003}, "", WidgetKind::kPeperoni, kIdentified},
    {UsbId{ids::kPeperoni, 0x0004}, "", WidgetKind::kPeperoni, kIdentified},
    {UsbId{ids::kPeperoni, 0x0008}, "", WidgetKind::kPeperoni, kIdentified},
    {UsbId{ids::kPeperoni, 0x0013}, "", WidgetKind::kPeperoni, kIdentified},
    {ids::kFt232, "", WidgetKind::kOpenDmx, kCandidate},
    {ids::kFt2232, "", WidgetKind::kOpenDmx, kCandidate},
    {ids::kFt4232, "", WidgetKind::kOpenDmx, kCandidate},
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
    return Classification{it->second, Confidence::kIdentified};
  }
  const std::string product = absl::AsciiStrToUpper(device.info.product);
  for (const Rule& rule : kRules) {
    if (Matches(rule, device.info, product)) {
      return Classification{rule.kind, rule.confidence};
    }
  }
  return std::nullopt;
}

}  // namespace wsc_server::usb_dmx

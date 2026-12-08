#include "src/usb_dmx/widget.h"

#include <array>
#include <optional>
#include <string_view>

#include "absl/time/time.h"

namespace wsc_server::usb_dmx {
namespace {

const absl::Duration k30Hz = absl::Seconds(1) / 30;
const absl::Duration k44Hz = absl::Seconds(1) / 44;

// One row per WidgetKind, in enum order (checked by the test).
const std::array<WidgetTraits, 12> kTraits = {{
    {WidgetKind::kOpenDmx, "Enttec Open DMX USB", "open-dmx", Timing::kServer,
     k30Hz, 1, true},
    {WidgetKind::kEnttecPro, "Enttec DMX USB Pro", "enttec-pro",
     Timing::kWidget, k44Hz, 1, true},
    {WidgetKind::kEnttecProMk2, "Enttec DMX USB Pro Mk2", "enttec-pro-mk2",
     Timing::kWidget, k44Hz, 2, true},
    {WidgetKind::kDmxKingUltra, "DMXKing ultraDMX", "dmxking-ultra",
     Timing::kWidget, k44Hz, 1, true},
    {WidgetKind::kDmxis, "DMXIS", "dmxis", Timing::kWidget, k44Hz, 1, true},
    {WidgetKind::kVince, "Vince USB-DMX512", "vince", Timing::kWidget, k44Hz, 1,
     false},
    {WidgetKind::kDmx4All, "DMX4ALL USB-DMX", "dmx4all", Timing::kWidget, k44Hz,
     1, false},
    {WidgetKind::kEurolite, "Eurolite USB-DMX512 Pro", "eurolite-pro",
     Timing::kWidget, k44Hz, 1, false},
    {WidgetKind::kNanoDmx, "DMX4ALL Nano DMX", "nano-dmx", Timing::kWidget,
     k44Hz, 1, false},
    {WidgetKind::kUsbDmxLegacy, "usbdmx.com interface", "usbdmx-legacy",
     Timing::kWidget, k44Hz, 1, false},
    {WidgetKind::kUdmx, "Anyma uDMX", "udmx", Timing::kWidget, k44Hz, 1, false},
    {WidgetKind::kPeperoni, "Peperoni USB-DMX", "peperoni", Timing::kWidget,
     k44Hz, 1, false},
}};

}  // namespace

const WidgetTraits& TraitsOf(WidgetKind kind) {
  return kTraits[static_cast<size_t>(kind)];
}

std::optional<WidgetKind> ParseWidgetKind(std::string_view api_name) {
  for (const WidgetTraits& traits : kTraits) {
    if (traits.api_name == api_name) return traits.kind;
  }
  return std::nullopt;
}

}  // namespace wsc_server::usb_dmx

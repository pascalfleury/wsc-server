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
    {.kind = WidgetKind::kOpenDmx,
     .name = "Enttec Open DMX USB",
     .api_name = "open-dmx",
     .timing = Timing::kServer,
     .min_frame_interval = k30Hz,
     .default_outputs = 1,
     .supported = true},
    {.kind = WidgetKind::kEnttecPro,
     .name = "Enttec DMX USB Pro",
     .api_name = "enttec-pro",
     .timing = Timing::kWidget,
     .min_frame_interval = k44Hz,
     .default_outputs = 1,
     .supported = true},
    {.kind = WidgetKind::kEnttecProMk2,
     .name = "Enttec DMX USB Pro Mk2",
     .api_name = "enttec-pro-mk2",
     .timing = Timing::kWidget,
     .min_frame_interval = k44Hz,
     .default_outputs = 2,
     .supported = true},
    {.kind = WidgetKind::kDmxKingUltra,
     .name = "DMXKing ultraDMX",
     .api_name = "dmxking-ultra",
     .timing = Timing::kWidget,
     .min_frame_interval = k44Hz,
     .default_outputs = 1,
     .supported = true},
    {.kind = WidgetKind::kDmxis,
     .name = "DMXIS",
     .api_name = "dmxis",
     .timing = Timing::kWidget,
     .min_frame_interval = k44Hz,
     .default_outputs = 1,
     .supported = true},
    {.kind = WidgetKind::kVince,
     .name = "Vince USB-DMX512",
     .api_name = "vince",
     .timing = Timing::kWidget,
     .min_frame_interval = k44Hz,
     .default_outputs = 1,
     .supported = false},
    {.kind = WidgetKind::kDmx4All,
     .name = "DMX4ALL USB-DMX",
     .api_name = "dmx4all",
     .timing = Timing::kWidget,
     .min_frame_interval = k44Hz,
     .default_outputs = 1,
     .supported = false},
    {.kind = WidgetKind::kEurolite,
     .name = "Eurolite USB-DMX512 Pro",
     .api_name = "eurolite-pro",
     .timing = Timing::kWidget,
     .min_frame_interval = k44Hz,
     .default_outputs = 1,
     .supported = false},
    {.kind = WidgetKind::kNanoDmx,
     .name = "DMX4ALL Nano DMX",
     .api_name = "nano-dmx",
     .timing = Timing::kWidget,
     .min_frame_interval = k44Hz,
     .default_outputs = 1,
     .supported = false},
    {.kind = WidgetKind::kUsbDmxLegacy,
     .name = "usbdmx.com interface",
     .api_name = "usbdmx-legacy",
     .timing = Timing::kWidget,
     .min_frame_interval = k44Hz,
     .default_outputs = 1,
     .supported = false},
    {.kind = WidgetKind::kUdmx,
     .name = "Anyma uDMX",
     .api_name = "udmx",
     .timing = Timing::kWidget,
     .min_frame_interval = k44Hz,
     .default_outputs = 1,
     .supported = false},
    {.kind = WidgetKind::kPeperoni,
     .name = "Peperoni USB-DMX",
     .api_name = "peperoni",
     .timing = Timing::kWidget,
     .min_frame_interval = k44Hz,
     .default_outputs = 1,
     .supported = false},
}};

}  // namespace

const WidgetTraits& TraitsOf(WidgetKind kind) {
  return kTraits[static_cast<size_t>(kind)];
}

std::span<const WidgetTraits> AllWidgets() { return kTraits; }

std::optional<WidgetKind> ParseWidgetKind(std::string_view api_name) {
  for (const WidgetTraits& traits : kTraits) {
    if (traits.api_name == api_name) return traits.kind;
  }
  return std::nullopt;
}

}  // namespace wsc_server::usb_dmx

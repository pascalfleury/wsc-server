#ifndef WSC_SERVER_SRC_USB_DMX_WIDGET_H_
#define WSC_SERVER_SRC_USB_DMX_WIDGET_H_

#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "absl/time/time.h"

namespace wsc_server::usb_dmx {

enum class WidgetKind : uint8_t {
  kOpenDmx,
  kEnttecPro,
  kEnttecProMk2,
  kDmxKingUltra,
  kDmxis,
  kVince,
  kDmx4All,
  kEurolite,
  kNanoDmx,
  kUsbDmxLegacy,
  kUdmx,
  kPeperoni,
};

// Who generates break, mark-after-break and the frame clock.
enum class Timing : uint8_t { kServer, kWidget };

struct WidgetTraits {
  WidgetKind kind;
  std::string_view name;      // "Enttec DMX USB Pro"
  std::string_view api_name;  // "enttec-pro", used in config and JSON
  Timing timing;
  absl::Duration min_frame_interval;
  uint8_t default_outputs;  // DMXKing devices report their own
  bool supported;           // false: listed, but no driver yet
};

const WidgetTraits& TraitsOf(WidgetKind kind);
// Every kind, in WidgetKind order.
std::span<const WidgetTraits> AllWidgets();
std::optional<WidgetKind> ParseWidgetKind(std::string_view api_name);

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_WIDGET_H_

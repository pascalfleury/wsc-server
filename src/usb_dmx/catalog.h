#ifndef WSC_SERVER_SRC_USB_DMX_CATALOG_H_
#define WSC_SERVER_SRC_USB_DMX_CATALOG_H_

#include <cstdint>
#include <optional>

#include "absl/container/flat_hash_map.h"
#include "src/usb_dmx/device_key.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server::usb_dmx {

enum class Confidence : uint8_t {
  kIdentified,  // the name, the ID or the configuration says what it is
  kNeedsProbe,  // ask the device (DMXKing labels) before deciding
  kCandidate,   // a guess: a generic FTDI chip is Open DMX, or not DMX at all
};

struct Classification {
  WidgetKind kind;
  Confidence confidence;
  friend bool operator==(const Classification&,
                         const Classification&) = default;
};

// Kinds set by the operator, per device; they beat every rule.
using KindOverrides = absl::flat_hash_map<DeviceKey, WidgetKind>;

// What a device is, by QLC+'s detection rules (USB_DMX.org). nullopt: no rule
// matches; a serial port is then listed as unrecognised.
std::optional<Classification> Classify(const KeyedDevice& device,
                                       const KindOverrides& overrides);

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_CATALOG_H_

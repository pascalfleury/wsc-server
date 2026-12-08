#ifndef WSC_SERVER_SRC_USB_DMX_API_USB_ID_H_
#define WSC_SERVER_SRC_USB_DMX_API_USB_ID_H_

#include <compare>
#include <cstdint>
#include <string>

#include "absl/strings/str_format.h"

namespace wsc_server::usb_dmx {

// A USB vendor and product ID, as in a TD USB address (spec 05).
struct UsbId {
  uint16_t vendor = 0;
  uint16_t product = 0;

  friend auto operator<=>(const UsbId&, const UsbId&) = default;
  template <typename H>
  friend H AbslHashValue(H h, const UsbId& id) {
    return H::combine(std::move(h), id.vendor, id.product);
  }
};

// "0403:6001".
inline std::string ToString(UsbId id) {
  return absl::StrFormat("%04x:%04x", id.vendor, id.product);
}

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_API_USB_ID_H_

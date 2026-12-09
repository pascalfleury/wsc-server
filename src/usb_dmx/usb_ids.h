#ifndef WSC_SERVER_SRC_USB_DMX_USB_IDS_H_
#define WSC_SERVER_SRC_USB_DMX_USB_IDS_H_

#include <cstdint>

#include "src/usb_dmx/api/usb_id.h"

// USB IDs of the detection rules (catalog.cc), from QLC+'s plugins.
namespace wsc_server::usb_dmx::ids {

inline constexpr uint16_t kFtdi = 0x0403;
inline constexpr uint16_t kAtmel = 0x03EB;
inline constexpr uint16_t kMicrochip = 0x04D8;
inline constexpr uint16_t kNxp = 0x1FC9;
inline constexpr uint16_t kObdev = 0x16C0;  // shared by many hobby devices
inline constexpr uint16_t kPeperoni = 0x0CE1;

inline constexpr UsbId kFt232 = {.vendor = kFtdi, .product = 0x6001};
inline constexpr UsbId kFt2232 = {.vendor = kFtdi, .product = 0x6010};
inline constexpr UsbId kFt4232 = {.vendor = kFtdi, .product = 0x6011};
inline constexpr UsbId kDmx4All = {.vendor = kFtdi, .product = 0xC850};
inline constexpr UsbId kNanoDmx = {.vendor = kAtmel, .product = 0x2018};
inline constexpr UsbId kEurolite = {.vendor = kMicrochip, .product = 0xFA63};
inline constexpr UsbId kDmxKingMax = {.vendor = kNxp, .product = 0x0094};
inline constexpr UsbId kUdmxShared = {.vendor = kObdev, .product = 0x05DC};
inline constexpr UsbId kUdmxAtmel = {.vendor = kAtmel, .product = 0x8888};

}  // namespace wsc_server::usb_dmx::ids

#endif  // WSC_SERVER_SRC_USB_DMX_USB_IDS_H_

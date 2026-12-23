#include "src/outputs/packet_ports.h"

#include <cstdint>
#include <optional>
#include <span>
#include <variant>

#include "absl/status/statusor.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "src/usb_dmx/api/dmx_ports.h"
#include "src/usb_dmx/api/usb_id.h"

namespace wsc_server {

absl::StatusOr<usb_dmx::PortSelector> PortsOf(const wsc::Packet& packet) {
  const auto* channels = std::get_if<wsc::StreamChannels>(&packet.body);
  if (channels == nullptr || !packet.transport) {
    return wsc::Invalid("DMX512 carries only STREAM_CHANNELS with a transport");
  }
  const wsc::TransportDescriptor& td = *packet.transport;
  usb_dmx::PortSelector selector{.usb = std::nullopt,
                                 .serial = std::nullopt,
                                 .universe = channels->universe};
  const std::span<const uint8_t> a = td.addr_data;
  if (td.addr_type == wsc::AddrType::kUsb) {  // [u16 vendor][u16 product]
    selector.usb =
        usb_dmx::UsbId{.vendor = static_cast<uint16_t>((a[0] << 8) | a[1]),
                       .product = static_cast<uint16_t>((a[2] << 8) | a[3])};
  } else if (td.addr_type == wsc::AddrType::kSerial) {  // [u8 port index]
    selector.serial = a[0];
  } else if (td.addr_type != wsc::AddrType::kNone) {
    return wsc::Invalid("DMX512 takes a USB, SERIAL or no address");
  }
  return selector;
}

}  // namespace wsc_server

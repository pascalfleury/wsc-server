#ifndef WSC_SERVER_SRC_USB_DMX_PROBE_H_
#define WSC_SERVER_SRC_USB_DMX_PROBE_H_

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "src/usb_dmx/catalog.h"
#include "src/usb_dmx/hal/serial_port.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server::usb_dmx {

// What a DMXKing device says about itself.
struct DmxKingInfo {
  uint16_t device_id = 0;
  std::string device_name;
  std::vector<uint8_t> outputs;  // physical ports set as DMX outputs
  friend bool operator==(const DmxKingInfo&, const DmxKingInfo&) = default;
};

// Sends a Pro-framed request and returns the data of the reply with the same
// label, skipping other messages; nullopt without one after ~100 ms.
std::optional<std::vector<uint8_t>> Ask(SerialPort& port, uint8_t label,
                                        std::span<const uint8_t> data = {});

// Asks a Pro-framed device for its DMXKing manufacturer and device name, and
// a DMXKing for its ports, as QLC+'s detectDMXKingDevice() does. nullopt: not
// a DMXKing, or no answer. Blocks up to ~100 ms per request.
std::optional<DmxKingInfo> ProbeDmxKing(SerialPort& port);

// How a device is driven: its kind and, per DMX output, the port index the
// widget's protocol uses (Mk2: 0 and 1; DMXKing: the physical port).
struct DeviceShape {
  WidgetKind kind;
  std::vector<uint8_t> outputs;
  bool rdm = false;  // does RDM, whatever version its firmware reports
  friend bool operator==(const DeviceShape&, const DeviceShape&) = default;
};

// The shape of a kind that needs no probe.
DeviceShape DefaultShape(WidgetKind kind);

// The shape after a probe, after QLC+'s DMXUSBWidget::widgets(): the
// ultraDMX MAX gets the outputs it reports (none without an answer); a
// "DMX USB PRO" / "ULTRADMX" device is an ultraDMX Pro with two outputs when
// it is DMXKing device 2, and an Enttec Pro otherwise.
DeviceShape ShapeAfterProbe(const Classification& classification,
                            const std::optional<DmxKingInfo>& info);

}  // namespace wsc_server::usb_dmx

#endif  // WSC_SERVER_SRC_USB_DMX_PROBE_H_

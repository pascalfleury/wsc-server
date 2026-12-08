#include "src/usb_dmx/usb_dmx_config.h"

#include <cstdint>
#include <string>
#include <string_view>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "src/usb_dmx/device_key.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server::usb_dmx {

absl::StatusOr<DeviceAssignment> ParseDeviceAssignment(std::string_view text) {
  const auto invalid = [text](std::string_view why) {
    return absl::InvalidArgumentError(absl::StrCat(
        "USB DMX assignment \"", text, "\": ", why,
        "; expected <serial or @location>=<kind or auto>:<universe>[+...]"));
  };
  const size_t equals = text.find('=');
  const size_t colon = text.find(':', equals);
  if (equals == 0 || equals == std::string_view::npos ||
      colon == std::string_view::npos) {
    return invalid("malformed");
  }
  DeviceAssignment assignment{.device = std::string(text.substr(0, equals)),
                              .kind = std::nullopt,
                              .universes = {}};
  if (assignment.device == "@") return invalid("no location after @");
  const std::string_view kind = text.substr(equals + 1, colon - equals - 1);
  if (kind != "auto") {
    assignment.kind = ParseWidgetKind(kind);
    if (!assignment.kind) return invalid(absl::StrCat("unknown kind ", kind));
  }
  for (const std::string_view part :
       absl::StrSplit(text.substr(colon + 1), '+')) {
    uint32_t universe = 0;
    if (!absl::SimpleAtoi(part, &universe) || universe > UINT16_MAX) {
      return invalid(absl::StrCat("bad universe \"", part, "\""));
    }
    assignment.universes.push_back(static_cast<uint16_t>(universe));
  }
  return assignment;
}

bool Names(const DeviceAssignment& assignment, const KeyedDevice& device) {
  if (assignment.device == device.key) return true;
  if (device.info.interface_number != 0) return false;
  if (BySocket(assignment)) {
    return std::string_view(assignment.device).substr(1) ==
           device.info.location;
  }
  return device.by_serial && assignment.device == device.info.serial;
}

}  // namespace wsc_server::usb_dmx

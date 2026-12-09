#include "src/usb_dmx/backend/linux/sysfs_scanner.h"

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <system_error>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/ascii.h"
#include "absl/strings/str_cat.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {
namespace {

namespace fs = std::filesystem;

// The first line of a sysfs attribute; empty when it does not exist.
std::string Attribute(const fs::path& dir, const char* name) {
  std::ifstream in(dir / name);
  std::string line;
  std::getline(in, line);
  return std::string(absl::StripAsciiWhitespace(line));
}

std::optional<uint16_t> Hex(const std::string& text) {
  uint16_t value = 0;
  const auto [end, ec] =
      std::from_chars(text.data(), text.data() + text.size(), value, 16);
  if (ec != std::errc() || end != text.data() + text.size() || text.empty()) {
    return std::nullopt;
  }
  return value;
}

// The tty's USB interface directory (it has bInterfaceNumber), searched
// upwards from the tty's device; nullopt for ttys not on USB.
std::optional<fs::path> UsbInterface(const fs::path& device,
                                     const fs::path& sys) {
  std::error_code ec;
  fs::path dir = fs::canonical(device, ec);
  if (ec) return std::nullopt;
  const fs::path root = fs::canonical(sys, ec);
  for (; !ec && dir.has_relative_path() && dir != root;
       dir = dir.parent_path()) {
    if (fs::exists(dir / "bInterfaceNumber", ec)) return dir;
  }
  return std::nullopt;
}

}  // namespace

absl::StatusOr<std::vector<UsbDeviceInfo>> SysfsScanner::Scan() {
  std::error_code ec;
  fs::directory_iterator ttys(sys_ / "class" / "tty", ec);
  if (ec) {
    return absl::UnavailableError(absl::StrCat(
        "cannot list ", (sys_ / "class" / "tty").string(), ": ", ec.message()));
  }
  std::vector<UsbDeviceInfo> devices;
  for (const fs::directory_entry& tty : ttys) {
    const std::optional<fs::path> interface =
        UsbInterface(tty.path() / "device", sys_);
    if (!interface) continue;
    const fs::path usb_device = interface->parent_path();
    const std::optional<uint16_t> vendor =
        Hex(Attribute(usb_device, "idVendor"));
    const std::optional<uint16_t> product =
        Hex(Attribute(usb_device, "idProduct"));
    const std::optional<uint16_t> number =
        Hex(Attribute(*interface, "bInterfaceNumber"));
    if (!vendor || !product || !number) continue;
    devices.push_back({
        .id = {.vendor = *vendor, .product = *product},
        .manufacturer = Attribute(usb_device, "manufacturer"),
        .product = Attribute(usb_device, "product"),
        .serial = Attribute(usb_device, "serial"),
        .location = usb_device.filename().string(),
        .interface_number = static_cast<uint8_t>(*number),
        .access = Access::kSerialPort,
        .port_path = (dev_ / tty.path().filename()).string(),
    });
  }
  // Directory order is arbitrary; keep scans comparable.
  std::ranges::sort(devices, {}, &UsbDeviceInfo::port_path);
  return devices;
}

}  // namespace wsc_server::usb_dmx

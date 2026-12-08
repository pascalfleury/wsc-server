#include "src/usb_dmx/backend/macos/iokit_scanner.h"

#include <CoreFoundation/CoreFoundation.h>
#include <IOKit/IOKitLib.h>
#include <IOKit/serial/IOSerialKeys.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_format.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {
namespace {

// A property of `entry` or of its nearest parent that has it, or null.
CFTypeRef Find(io_registry_entry_t entry, const char* key) {
  const CFStringRef name = CFStringCreateWithCString(kCFAllocatorDefault, key,
                                                     kCFStringEncodingUTF8);
  const CFTypeRef value = IORegistryEntrySearchCFProperty(
      entry, kIOServicePlane, name, kCFAllocatorDefault,
      kIORegistryIterateRecursively | kIORegistryIterateParents);
  CFRelease(name);
  return value;
}

std::string String(io_registry_entry_t entry, const char* key) {
  const CFTypeRef value = Find(entry, key);
  if (value == nullptr) return "";
  std::string text;
  if (CFGetTypeID(value) == CFStringGetTypeID()) {
    std::array<char, 256> buffer{};
    if (CFStringGetCString(static_cast<CFStringRef>(value), buffer.data(),
                           buffer.size(), kCFStringEncodingUTF8)) {
      text = buffer.data();
    }
  }
  CFRelease(value);
  return text;
}

std::optional<uint32_t> Number(io_registry_entry_t entry, const char* key) {
  const CFTypeRef value = Find(entry, key);
  if (value == nullptr) return std::nullopt;
  std::optional<uint32_t> number;
  int64_t n = 0;
  if (CFGetTypeID(value) == CFNumberGetTypeID() &&
      CFNumberGetValue(static_cast<CFNumberRef>(value), kCFNumberSInt64Type,
                       &n)) {
    number = static_cast<uint32_t>(n);
  }
  CFRelease(value);
  return number;
}

}  // namespace

absl::StatusOr<std::vector<UsbDeviceInfo>> IoKitScanner::Scan() {
  const CFMutableDictionaryRef match =
      IOServiceMatching(kIOSerialBSDServiceValue);
  if (match == nullptr) return absl::InternalError("IOServiceMatching failed");
  CFDictionarySetValue(match, CFSTR(kIOSerialBSDTypeKey),
                       CFSTR(kIOSerialBSDAllTypes));
  io_iterator_t it = 0;
  // Consumes `match`.
  if (IOServiceGetMatchingServices(kIOMainPortDefault, match, &it) !=
      KERN_SUCCESS) {
    return absl::UnavailableError("cannot list the serial ports");
  }
  std::vector<UsbDeviceInfo> devices;
  for (io_object_t port = IOIteratorNext(it); port != 0;
       port = IOIteratorNext(it)) {
    const std::optional<uint32_t> vendor = Number(port, "idVendor");
    const std::optional<uint32_t> product = Number(port, "idProduct");
    const std::string path = String(port, kIOCalloutDeviceKey);
    if (vendor && product && !path.empty()) {  // a USB serial port
      UsbDeviceInfo info;
      info.id = {.vendor = static_cast<uint16_t>(*vendor),
                 .product = static_cast<uint16_t>(*product)};
      info.manufacturer = String(port, "USB Vendor Name");
      info.product = String(port, "USB Product Name");
      info.serial = String(port, "USB Serial Number");
      info.location =
          absl::StrFormat("%08x", Number(port, "locationID").value_or(0));
      info.interface_number =
          static_cast<uint8_t>(Number(port, "bInterfaceNumber").value_or(0));
      info.access = Access::kSerialPort;
      info.port_path = path;
      devices.push_back(std::move(info));
    }
    IOObjectRelease(port);
  }
  IOObjectRelease(it);
  std::ranges::sort(devices, {}, &UsbDeviceInfo::port_path);
  return devices;
}

}  // namespace wsc_server::usb_dmx

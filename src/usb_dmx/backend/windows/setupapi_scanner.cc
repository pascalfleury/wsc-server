#include "src/usb_dmx/backend/windows/setupapi_scanner.h"

// clang-format off: windows.h first, initguid.h before the GUIDs.
#include <windows.h>
#include <initguid.h>
#include <cfgmgr32.h>
#include <devpkey.h>
#include <ntddser.h>
#include <setupapi.h>
// clang-format on

#include <algorithm>
#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "src/usb_dmx/hal/usb_device_info.h"

namespace wsc_server::usb_dmx {
namespace {

std::string Narrow(std::wstring_view text) {
  if (text.empty()) return "";
  const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(),
                                       static_cast<int>(text.size()), nullptr,
                                       0, nullptr, nullptr);
  std::string out(static_cast<size_t>(size), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
                      out.data(), size, nullptr, nullptr);
  return out;
}

// A string registry property of the device (the first of a multi-string).
std::string Property(HDEVINFO set, SP_DEVINFO_DATA& device, DWORD property) {
  std::array<wchar_t, 512> buffer{};
  if (!SetupDiGetDeviceRegistryPropertyW(
          set, &device, property, nullptr,
          reinterpret_cast<BYTE*>(buffer.data()),
          static_cast<DWORD>(buffer.size() * sizeof(wchar_t)), nullptr)) {
    return "";
  }
  return Narrow(buffer.data());
}

// The product string the device itself reports over USB.
std::string BusReportedName(HDEVINFO set, SP_DEVINFO_DATA& device) {
  std::array<wchar_t, 512> buffer{};
  DEVPROPTYPE type = 0;
  if (!SetupDiGetDevicePropertyW(
          set, &device, &DEVPKEY_Device_BusReportedDeviceDesc, &type,
          reinterpret_cast<BYTE*>(buffer.data()),
          static_cast<DWORD>(buffer.size() * sizeof(wchar_t)), nullptr, 0)) {
    return "";
  }
  return Narrow(buffer.data());
}

std::string PortName(HDEVINFO set, SP_DEVINFO_DATA& device) {
  const HKEY key = SetupDiOpenDevRegKey(set, &device, DICS_FLAG_GLOBAL, 0,
                                        DIREG_DEV, KEY_READ);
  if (key == INVALID_HANDLE_VALUE) return "";
  std::array<wchar_t, 64> buffer{};
  DWORD size = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
  DWORD type = 0;
  const LSTATUS status =
      RegQueryValueExW(key, L"PortName", nullptr, &type,
                       reinterpret_cast<BYTE*>(buffer.data()), &size);
  RegCloseKey(key);
  if (status != ERROR_SUCCESS || type != REG_SZ) return "";
  return Narrow(buffer.data());
}

std::string InstanceId(DEVINST instance) {
  std::array<wchar_t, MAX_DEVICE_ID_LEN + 1> buffer{};
  if (CM_Get_Device_IDW(instance, buffer.data(),
                        static_cast<ULONG>(buffer.size()), 0) != CR_SUCCESS) {
    return "";
  }
  return Narrow(buffer.data());
}

// "USB\VID_0403&PID_6001\A6008XYZ": the serial number, the last part, unless
// Windows made it up (it then holds '&').
std::string SerialOf(std::string_view usb_instance_id) {
  const size_t slash = usb_instance_id.rfind('\\');
  if (slash == std::string_view::npos) return "";
  const std::string_view last = usb_instance_id.substr(slash + 1);
  return last.find('&') == std::string_view::npos ? std::string(last) : "";
}

// The `digits` hex digits after `tag` ("VID_0403": 4, "MI_01": 2).
bool Hex(std::string_view id, std::string_view tag, size_t digits,
         uint16_t& out) {
  const size_t at = id.find(tag);
  uint32_t value = 0;
  if (at == std::string_view::npos || id.size() < at + tag.size() + digits ||
      !absl::SimpleHexAtoi(id.substr(at + tag.size(), digits), &value)) {
    return false;
  }
  out = static_cast<uint16_t>(value);
  return true;
}

}  // namespace

bool ParseUsbIds(std::string_view id, std::string_view serial,
                 UsbDeviceInfo& info) {
  if (!Hex(id, "VID_", 4, info.id.vendor) ||
      !Hex(id, "PID_", 4, info.id.product)) {
    return false;
  }
  uint16_t interface_number = 0;
  info.interface_number = 0;
  if (Hex(id, "MI_", 2, interface_number)) {
    info.interface_number = static_cast<uint8_t>(interface_number);
  } else if (id.starts_with("FTDIBUS\\") && !serial.empty()) {
    // FTDI's own driver: "+<serial><channel letter>\" on multi-port chips.
    const size_t at = id.find(absl::StrCat("+", serial));
    const size_t letter = at + 1 + serial.size();
    if (at != std::string_view::npos && letter + 1 < id.size() &&
        id[letter] >= 'A' && id[letter] <= 'D' && id[letter + 1] == '\\') {
      info.interface_number = static_cast<uint8_t>(id[letter] - 'A');
    }
  }
  return true;
}

absl::StatusOr<std::vector<UsbDeviceInfo>> SetupApiScanner::Scan() {
  const HDEVINFO set =
      SetupDiGetClassDevsW(&GUID_DEVINTERFACE_COMPORT, nullptr, nullptr,
                           DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
  if (set == INVALID_HANDLE_VALUE) {
    return absl::UnavailableError("cannot list the COM ports");
  }
  std::vector<UsbDeviceInfo> devices;
  SP_DEVINFO_DATA device{};
  device.cbSize = sizeof(device);
  for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &device); ++i) {
    // The USB device above the COM port's own instance (FTDIBUS\...,
    // USB\...&MI_01\...) holds the serial number.
    const std::string own_id = InstanceId(device.DevInst);
    std::string usb_id;
    for (DEVINST node = device.DevInst, parent = 0;
         CM_Get_Parent(&parent, node, 0) == CR_SUCCESS; node = parent) {
      const std::string id = InstanceId(node);
      if (id.starts_with("USB\\") && id.find("&MI_") == std::string::npos) {
        usb_id = id;
        break;
      }
    }
    if (usb_id.empty() && own_id.starts_with("USB\\")) usb_id = own_id;
    UsbDeviceInfo info;
    info.serial = SerialOf(usb_id);
    if (!ParseUsbIds(own_id, info.serial, info)) continue;
    const std::string port = PortName(set, device);
    if (port.empty()) continue;
    info.manufacturer = Property(set, device, SPDRP_MFG);
    info.product = BusReportedName(set, device);
    info.location = Property(set, device, SPDRP_LOCATION_INFORMATION);
    if (info.location.empty()) info.location = usb_id;
    info.access = Access::kSerialPort;
    info.port_path = absl::StrCat("\\\\.\\", port);
    devices.push_back(std::move(info));
  }
  SetupDiDestroyDeviceInfoList(set);
  std::ranges::sort(devices, {}, &UsbDeviceInfo::port_path);
  return devices;
}

}  // namespace wsc_server::usb_dmx

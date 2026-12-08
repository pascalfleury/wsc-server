// usb_dmx_list: prints the USB DMX device table, for hardware bring-up and
// for writing --usb_dmx flags. A composition root (D-33): it alone, with the
// app, joins the OS backend and the logic.
#include <cstdlib>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/flags/usage.h"
#include "absl/log/initialize.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "src/usb_dmx/api/device_table.h"
#include "src/usb_dmx/api/usb_id.h"
#include "src/usb_dmx/backend/backend.h"
#include "src/usb_dmx/device_monitor.h"
#include "src/usb_dmx/probe.h"
#include "src/usb_dmx/usb_dmx_config.h"

ABSL_FLAG(bool, probe, false,
          "Ask Pro-style widgets what they are (writes Pro-framed requests to "
          "the devices named \"DMX USB PRO\" or \"ultraDMX\").");
ABSL_FLAG(std::vector<std::string>, usb_dmx, {},
          "Assignments as for wsc-server, to see how they match.");

namespace wsc_server::usb_dmx {
namespace {

const char* Name(DeviceState state) {
  switch (state) {
    case DeviceState::kPresent:
      return "present";
    case DeviceState::kProbing:
      return "not probed (use --probe)";
    case DeviceState::kGone:
      return "gone";
    case DeviceState::kNoAccess:
      return "no access";
  }
  return "?";
}

const char* Name(PortState state) {
  switch (state) {
    case PortState::kUnassigned:
      return "unassigned";
    case PortState::kReady:
      return "ready";
    case PortState::kOffline:
      return "offline";
    case PortState::kError:
      return "error";
  }
  return "?";
}

void Print(const DeviceTable& table) {
  if (table.devices.empty()) std::cout << "No USB serial ports found.\n";
  for (const DeviceEntry& d : table.devices) {
    std::cout << d.port_path << "  " << ToString(d.id) << "  \"" << d.product
              << "\""
              << (d.serial.empty() ? "" : absl::StrCat("  S/N ", d.serial))
              << "\n  key " << d.key
              << (d.by_serial ? "" : "  (no unique serial: keyed by socket)")
              << "\n  " << (d.kind.empty() ? "-" : d.kind) << " ("
              << d.confidence << "), " << Name(d.state)
              << (d.error.empty() ? "" : absl::StrCat(": ", d.error)) << "\n";
    for (const DmxPortEntry& p : d.ports) {
      std::cout << "  port " << int{p.index} << ": "
                << (p.universe ? absl::StrCat("universe ", *p.universe)
                               : std::string("no universe"))
                << ", " << Name(p.state)
                << (p.error.empty() ? "" : absl::StrCat(": ", p.error)) << "\n";
    }
  }
  for (const IdentityWarning& w : table.warnings) {
    std::cout << "warning: " << w.message << "\n";
  }
}

absl::Status Run() {
  UsbDmxConfig config;
  for (const std::string& text : absl::GetFlag(FLAGS_usb_dmx)) {
    absl::StatusOr<DeviceAssignment> assignment = ParseDeviceAssignment(text);
    if (!assignment.ok()) return assignment.status();
    config.devices.push_back(*std::move(assignment));
  }
  const std::unique_ptr<DeviceScanner> scanner = MakeDeviceScanner();
  const std::unique_ptr<SerialPortOpener> opener = MakeSerialPortOpener();
  absl::StatusOr<std::vector<UsbDeviceInfo>> scan = scanner->Scan();
  if (!scan.ok()) return scan.status();

  DeviceMonitor monitor(std::move(config));
  const DeviceMonitor::Actions actions = monitor.OnScan(*std::move(scan));
  if (absl::GetFlag(FLAGS_probe)) {
    for (const KeyedDevice& device : actions.probe) {
      std::optional<DmxKingInfo> info;
      absl::StatusOr<std::unique_ptr<SerialPort>> port =
          opener->Open(device.info.port_path);
      if (port.ok()) {
        info = ProbeDmxKing(**port);
      } else {
        std::cout << "cannot probe " << device.info.port_path << ": "
                  << port.status().message() << "\n";
      }
      // Opens nothing: the listing only shows what the server would do.
      (void)monitor.OnProbed(device.key, info);
    }
  }
  Print(monitor.table());
  return absl::OkStatus();
}

}  // namespace
}  // namespace wsc_server::usb_dmx

int main(int argc, char** argv) {
  absl::SetProgramUsageMessage(
      "Lists the USB DMX interfaces the server can see.");
  absl::ParseCommandLine(argc, argv);
  absl::InitializeLog();
  const absl::Status status = wsc_server::usb_dmx::Run();
  if (status.ok()) return EXIT_SUCCESS;
  std::cerr << "usb_dmx_list: " << status << "\n";
  return EXIT_FAILURE;
}

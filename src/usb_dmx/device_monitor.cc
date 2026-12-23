#include "src/usb_dmx/device_monitor.h"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "src/usb_dmx/api/device_list.h"
#include "src/usb_dmx/api/usb_id.h"
#include "src/usb_dmx/catalog.h"
#include "src/usb_dmx/device_key.h"
#include "src/usb_dmx/probe.h"
#include "src/usb_dmx/scan_diff.h"
#include "src/usb_dmx/usb_dmx_config.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server::usb_dmx {
namespace {

std::string Describe(const KeyedDevice& device) {
  return absl::StrCat(device.info.product.empty() ? ToString(device.info.id)
                                                  : device.info.product,
                      device.info.serial.empty()
                          ? ""
                          : absl::StrCat(" (S/N ", device.info.serial, ")"),
                      " on ", device.info.port_path);
}

const char* ConfidenceName(const std::optional<Classification>& c,
                           bool probed) {
  if (!c) return "unrecognised";
  if (probed) return "probed";
  // kNeedsProbe before its probe is a candidate too.
  return c->confidence == Confidence::kIdentified ? "identified" : "candidate";
}

}  // namespace

DeviceMonitor::Actions DeviceMonitor::OnScan(std::vector<UsbDeviceInfo> scan) {
  std::vector<KeyedDevice> keyed = AssignKeys(std::move(scan));
  const ScanDiff diff = Diff(last_scan_, keyed);
  last_scan_ = std::move(keyed);
  Actions actions;
  for (const DeviceKey& key : diff.removed) {
    const auto it = devices_.find(key);
    if (it == devices_.end()) continue;
    LOG(INFO) << "USB DMX: " << Describe(it->second.device) << " unplugged";
    if (it->second.open) actions.close.push_back(key);
    if (it->second.assignment) {
      it->second.state = DeviceState::kGone;  // kept: its universes are known
      it->second.open = false;
      it->second.error.clear();
    } else {
      devices_.erase(it);
    }
  }
  for (const KeyedDevice& device : diff.added) Add(device, actions);
  // A device that failed and is still here: a quick re-plug keeps its path,
  // and udev gives a new one its group a moment after it appears.
  for (const KeyedDevice& device : last_scan_) {
    const auto it = devices_.find(device.key);
    if (it == devices_.end() || it->second.open || it->second.error.empty()) {
      continue;
    }
    if (it->second.state == DeviceState::kNoAccess) {
      it->second.state = DeviceState::kPresent;
    }
    MaybeOpen(it->second, actions);
  }
  Publish();
  return actions;
}

void DeviceMonitor::Add(const KeyedDevice& device, Actions& actions) {
  Tracked tracked;
  tracked.device = device;
  for (const DeviceAssignment& assignment : config_.devices) {
    if (Names(assignment, device)) {
      tracked.assignment = assignment;
      break;
    }
  }
  KindOverrides overrides;
  if (tracked.assignment && tracked.assignment->kind) {
    overrides[device.key] = *tracked.assignment->kind;
  }
  tracked.classification = Classify(device, overrides);
  LOG(INFO) << "USB DMX: " << Describe(device) << " plugged in, "
            << (tracked.classification
                    ? TraitsOf(tracked.classification->kind).name
                    : "not a DMX interface we know");
  if (!device.by_serial) {
    LOG(WARNING) << "USB DMX: " << Describe(device)
                 << " has no unique serial number; it is identified by its "
                    "USB socket @"
                 << device.info.location
                 << ", so moving it to another socket needs a new mapping";
  }
  if (tracked.classification) {
    if (tracked.classification->confidence == Confidence::kNeedsProbe) {
      tracked.state = DeviceState::kProbing;
      actions.probe.push_back(device);
    } else {
      tracked.shape = DefaultShape(tracked.classification->kind);
    }
  }
  Tracked& stored = devices_[device.key] = std::move(tracked);
  MaybeOpen(stored, actions);
}

DeviceMonitor::Actions DeviceMonitor::OnProbed(
    const DeviceKey& key, const std::optional<DmxKingInfo>& info) {
  Actions actions;
  const auto it = devices_.find(key);
  if (it == devices_.end()) return actions;  // unplugged meanwhile
  Tracked& tracked = it->second;
  const std::optional<Classification>& classification = tracked.classification;
  if (tracked.state != DeviceState::kProbing || !classification) return actions;
  tracked.state = DeviceState::kPresent;
  tracked.probed = true;
  tracked.shape = ShapeAfterProbe(*classification, info);
  LOG(INFO) << "USB DMX: " << Describe(tracked.device) << " is a "
            << TraitsOf(tracked.shape->kind).name << " with "
            << tracked.shape->outputs.size() << " DMX output(s)";
  MaybeOpen(tracked, actions);
  Publish();
  return actions;
}

void DeviceMonitor::MaybeOpen(Tracked& tracked, Actions& actions) {
  if (tracked.state != DeviceState::kPresent || tracked.open ||
      !tracked.shape || !tracked.assignment ||
      tracked.assignment->universes.empty() || tracked.shape->outputs.empty()) {
    return;
  }
  const WidgetTraits& traits = TraitsOf(tracked.shape->kind);
  if (!traits.supported) {
    tracked.error = absl::StrCat("no driver for ", traits.name, " yet");
    return;
  }
  Open open{.key = tracked.device.key,
            .port_path = tracked.device.info.port_path,
            .shape = *tracked.shape,
            .port_ids = {},
            .id = tracked.device.info.id,
            .rdm = tracked.assignment->rdm,
            .rdm_timeout = tracked.assignment->rdm_timeout};
  for (size_t i = 0; i < tracked.shape->outputs.size(); ++i) {
    open.port_ids.push_back(
        PortId(tracked.device.key, static_cast<uint8_t>(i)));
  }
  tracked.open = true;  // until OnOpened() says otherwise
  actions.open.push_back(std::move(open));
}

void DeviceMonitor::OnOpened(const DeviceKey& key, const absl::Status& status) {
  const auto it = devices_.find(key);
  if (it == devices_.end()) return;
  Tracked& tracked = it->second;
  if (status.ok()) {
    tracked.error.clear();
  } else {
    tracked.open = false;
    if (absl::IsPermissionDenied(status)) {
      tracked.state = DeviceState::kNoAccess;
    }
    if (tracked.error != status.message()) {  // it is retried every scan
      LOG(WARNING) << "USB DMX: cannot open " << Describe(tracked.device)
                   << ": " << status.message();
    }
    tracked.error = std::string(status.message());
  }
  Publish();
}

void DeviceMonitor::OnFailed(const DeviceKey& key, const absl::Status& status) {
  const auto it = devices_.find(key);
  if (it == devices_.end()) return;
  it->second.open = false;
  it->second.error = std::string(status.message());
  LOG(WARNING) << "USB DMX: " << Describe(it->second.device)
               << " stopped: " << status.message();
  Publish();
}

uint32_t DeviceMonitor::PortId(const DeviceKey& key, uint8_t index) {
  const auto [it, inserted] =
      port_ids_.try_emplace({key, index}, next_port_id_);
  if (inserted) ++next_port_id_;
  return it->second;
}

DeviceEntry DeviceMonitor::Entry(const Tracked& tracked) {
  const UsbDeviceInfo& info = tracked.device.info;
  DeviceEntry entry{
      .key = tracked.device.key,
      .by_serial = tracked.device.by_serial,
      .id = info.id,
      .manufacturer = info.manufacturer,
      .product = info.product,
      .serial = info.serial,
      .port_path = info.port_path,
      .kind = "",
      .confidence = ConfidenceName(tracked.classification, tracked.probed),
      .state = tracked.state,
      .error = tracked.error,
      .ports = {}};
  if (!tracked.shape) {
    if (tracked.classification) {
      entry.kind = std::string(TraitsOf(tracked.classification->kind).api_name);
    }
    return entry;
  }
  entry.kind = std::string(TraitsOf(tracked.shape->kind).api_name);
  for (size_t i = 0; i < tracked.shape->outputs.size(); ++i) {
    const auto index = static_cast<uint8_t>(i);
    DmxPortEntry port{.port_id = PortId(tracked.device.key, index),
                      .index = index,
                      .universe = std::nullopt,
                      .state = PortState::kUnassigned,
                      .error = ""};
    if (tracked.assignment && i < tracked.assignment->universes.size()) {
      port.universe = tracked.assignment->universes[i];
      if (tracked.state == DeviceState::kGone) {
        port.state = PortState::kOffline;
      } else if (tracked.open) {
        port.state = PortState::kReady;
      } else {
        port.state = PortState::kError;
        port.error = tracked.error;
      }
    }
    entry.ports.push_back(std::move(port));
  }
  return entry;
}

std::vector<IdentityWarning> DeviceMonitor::Warnings() const {
  std::vector<IdentityWarning> warnings;
  for (const auto& [key, tracked] : devices_) {
    if (tracked.state != DeviceState::kGone && tracked.assignment &&
        BySocket(*tracked.assignment)) {
      warnings.push_back(
          {IdentityWarningKind::kSocketKeyed,
           {key},
           absl::StrCat(Describe(tracked.device), " is assigned by USB socket ",
                        tracked.assignment->device,
                        "; swapping the cables between sockets swaps the "
                        "universes")});
    }
  }
  for (const DeviceAssignment& assignment : config_.devices) {
    if (BySocket(assignment)) {
      // A socket-keyed device gone, and one of its type in a socket nobody
      // configured: it was probably moved.
      for (const auto& [gone_key, gone] : devices_) {
        if (gone.state != DeviceState::kGone || !gone.assignment ||
            gone.assignment->device != assignment.device) {
          continue;
        }
        for (const auto& [key, other] : devices_) {
          if (other.state != DeviceState::kGone && !other.assignment &&
              !other.device.by_serial &&
              other.device.info.id == gone.device.info.id) {
            warnings.push_back(
                {IdentityWarningKind::kMaybeMoved,
                 {gone_key, key},
                 absl::StrCat(Describe(other.device),
                              " was probably moved from ", assignment.device,
                              "; confirm to move its mapping")});
          }
        }
      }
      continue;
    }
    std::vector<DeviceKey> sharing;
    for (const auto& [key, tracked] : devices_) {
      if (tracked.state != DeviceState::kGone && !tracked.device.by_serial &&
          tracked.device.info.serial == assignment.device) {
        sharing.push_back(key);
      }
    }
    if (sharing.size() > 1) {
      warnings.push_back(
          {IdentityWarningKind::kSerialShared, sharing,
           absl::StrCat(sharing.size(), " devices report serial ",
                        assignment.device, " (", absl::StrJoin(sharing, ", "),
                        "); say which is which by USB socket")});
    }
  }
  return warnings;
}

void DeviceMonitor::Publish() {
  std::vector<DeviceEntry> devices;
  devices.reserve(devices_.size());
  // The number of each configured device's first output.
  std::map<std::string, uint32_t> first;
  uint32_t number = 0;
  for (const DeviceAssignment& assignment : config_.devices) {
    first.try_emplace(assignment.device, number);
    number += static_cast<uint32_t>(assignment.universes.size());
  }
  for (const auto& [key, tracked] : devices_) {
    devices.push_back(Entry(tracked));
    for (DmxPortEntry& port : devices.back().ports) {
      port.number = port.universe
                        ? first.at(tracked.assignment->device) + port.index
                        : number++;
    }
  }
  std::vector<IdentityWarning> warnings = Warnings();
  if (devices == table_.devices && warnings == table_.warnings) return;
  table_.devices = std::move(devices);
  table_.warnings = std::move(warnings);
  ++table_.version;
}

}  // namespace wsc_server::usb_dmx

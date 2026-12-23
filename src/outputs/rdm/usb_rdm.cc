#include "src/outputs/rdm/usb_rdm.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/time/time.h"

namespace wsc_server {

UsbRdm::UsbRdm(RdmAdapter& adapter, usb_dmx::DmxPortDirectory& ports,
               Metrics& metrics)
    : adapter_(adapter),
      ports_(ports),
      transactions_(
          adapter.uid(),
          [&ports](const RdmPort& port, std::span<const uint8_t> message) {
            ports.SendRdm(std::get<UsbPort>(port).port_id,
                          {message.begin(), message.end()});
            return absl::OkStatus();
          },
          metrics,
          {.devices = [this] { return Devices(RdmQuery{}); },
           .on_queued = [&adapter](
                            const RdmPort& /*port*/,
                            const rdm::Response& r) { adapter.OnQueued(r); }}) {
  adapter.Add(*this);
}

void UsbRdm::OnRdm(uint32_t port_id, std::vector<uint8_t> message) {
  adapter_.Post([this, port_id, message = std::move(message)](absl::Time now) {
    if (const auto it = outputs_.find(port_id); it != outputs_.end()) {
      transactions_.OnRdm(it->second.port, message, now);
    }
  });
}

void UsbRdm::OnDevices(uint32_t port_id, const usb_dmx::UsbId& usb_id,
                       std::vector<rdm::Uid> uids) {
  adapter_.Post([this, port = UsbPort{.port_id = port_id, .usb_id = usb_id},
                 uids = std::move(uids)](absl::Time now) mutable {
    if (uids.empty()) {
      changes_ += outputs_.erase(port.port_id);
      return;
    }
    Output& output = outputs_[port.port_id];
    if (output.uids != uids) ++changes_;
    output = {.port = port, .uids = std::move(uids), .last_seen = now};
  });
}

std::vector<RdmDevice> UsbRdm::Devices(const RdmQuery& query) const {
  std::optional<uint32_t> only;
  if (query.serial_port) {
    for (const auto& device : ports_.Table().devices) {
      for (const auto& port : device.ports) {
        if (port.number == *query.serial_port) only = port.port_id;
      }
    }
    if (!only) return {};
  }
  std::vector<RdmDevice> list;
  for (const auto& [port_id, output] : outputs_) {
    if (only && port_id != *only) continue;
    if (query.usb_id && output.port.usb_id != *query.usb_id) continue;
    for (const rdm::Uid& uid : output.uids) {
      list.push_back(
          {.uid = uid, .port = output.port, .last_seen = output.last_seen});
    }
  }
  std::ranges::sort(list, {}, &RdmDevice::uid);
  return list;
}

void UsbRdm::Request(const RdmPort& port, RdmQuery query, SourceId source,
                     absl::Time /*now*/, Done done) {
  transactions_.Add(port, std::move(query), source, std::move(done));
}

}  // namespace wsc_server

#include "src/outputs/rdm/rdm_devices.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/time/time.h"
#include "src/platform/ip_address.h"

namespace wsc_server {

RdmDevices::Port* RdmDevices::Heard(const GatewayPort& port, absl::Time now) {
  if (excluded_.contains(port.port_address)) return nullptr;
  auto it = ports_.find(port);
  if (it == ports_.end()) {
    if (ports_.size() >= kMaxPorts) return nullptr;
    it = ports_
             .emplace(port,
                      Port{.tables = {}, .last_heard = now, .next_ask = now})
             .first;
  }
  it->second.last_heard = now;
  return &it->second;
}

void RdmDevices::OnNode(const artnet::Node& node, absl::Time now) {
  for (const uint16_t port_address : node.rdm_port_addresses) {
    Heard({.ip = node.ip, .port_address = port_address}, now);
  }
}

void RdmDevices::OnTodData(const Ipv4Address& from, const artnet::TodData& tod,
                           absl::Time now) {
  Port* port = Heard({.ip = from, .port_address = tod.port_address}, now);
  if (port == nullptr) return;
  if (!tod.available) {
    port->next_ask = std::min(port->next_ask, now + kAskAgain);
    return;
  }
  const std::pair key(tod.bind_index, tod.port);
  if (!port->tables.contains(key) && port->tables.size() >= kMaxTables) return;
  Table& table = port->tables[key];
  if (tod.block_count == 0) {
    table.partial.clear();
    table.next_block = 0;
  }
  if (tod.block_count != table.next_block) {  // a block was lost
    table.partial.clear();
    table.next_block = -1;
    return;
  }
  ++table.next_block;
  for (const std::array<uint8_t, 6>& uid : tod.uids) {
    table.partial.push_back(rdm::UidFromBytes(uid));
  }
  if (table.partial.size() > kMaxDevices) {
    table.partial.clear();
    table.next_block = -1;
    return;
  }
  // An empty block ends the table too: a gateway that counts wrong.
  if (table.partial.size() < tod.uid_total && !tod.uids.empty()) return;
  size_t others = 0;
  for (const auto& [id, each] : ports_) {
    for (const auto& [where, other] : each.tables) {
      if (&other != &table) others += other.uids.size();
    }
  }
  if (others + table.partial.size() > max_devices_.Get()) {
    LOG_EVERY_N_SEC(WARNING, 5)
        << "RDM: a device table over the limit of " << max_devices_.Get()
        << " devices was dropped (/limits/rdm_devices)";
    table.partial.clear();
    table.next_block = -1;
    return;
  }
  if (table.uids != table.partial) ++changes_;
  table.uids = std::exchange(table.partial, {});
  table.next_block = -1;
  table.last_seen = now;
}

absl::Time RdmDevices::Tick(absl::Time now) {
  absl::Time next = absl::InfiniteFuture();
  std::erase_if(ports_, [&](auto& entry) {
    auto& [id, port] = entry;
    std::erase_if(port.tables, [this, now](auto& entry) {
      Table& table = entry.second;
      if (table.last_seen + kTimeout > now) return false;
      if (!table.uids.empty()) ++changes_;
      table.uids.clear();
      return table.partial.empty();  // else the first blocks of the next
    });
    if (port.last_heard + kTimeout <= now) return true;
    if (port.next_ask <= now) {
      port.next_ask = now + kAskInterval;
      std::array<uint8_t, artnet::kTodRequestSize> request{};
      if (artnet::EncodeTodRequest(id.port_address, request).ok()) {
        const absl::Status sent =
            sender_.Send({.address = id.ip, .port = artnet::kPort}, request);
        if (!sent.ok()) {
          LOG_EVERY_N_SEC(WARNING, 5) << "ArtTodRequest: " << sent;
        }
      }
    }
    next = std::min({next, port.next_ask, port.last_heard + kTimeout});
    for (const auto& [key, table] : port.tables) {
      if (table.last_seen + kTimeout > now) {
        next = std::min(next, table.last_seen + kTimeout);
      }
    }
    return false;
  });
  return next;
}

std::vector<RdmDevice> RdmDevices::List(
    const std::optional<Ipv4Address>& gateway) const {
  std::map<std::pair<rdm::Uid, GatewayPort>, absl::Time> devices;
  for (const auto& [id, port] : ports_) {
    if (gateway && id.ip != *gateway) continue;
    for (const auto& [key, table] : port.tables) {
      for (const rdm::Uid& uid : table.uids) {
        if (rdm::IsBroadcast(uid)) continue;
        absl::Time& seen =
            devices.try_emplace({uid, id}, absl::InfinitePast()).first->second;
        seen = std::max(seen, table.last_seen);
      }
    }
  }
  std::vector<RdmDevice> list;
  list.reserve(devices.size());
  for (const auto& [key, last_seen] : devices) {
    list.push_back(
        {.uid = key.first, .port = key.second, .last_seen = last_seen});
  }
  return list;
}

}  // namespace wsc_server

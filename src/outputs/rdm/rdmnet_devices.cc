#include "src/outputs/rdm/rdmnet_devices.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <span>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/time/time.h"

namespace wsc_server {
namespace {

// E1.37-7
constexpr uint16_t kEndpointList = 0x0900;
constexpr uint16_t kEndpointListChange = 0x0901;
constexpr uint16_t kEndpointResponders = 0x090B;
constexpr uint16_t kEndpointResponderListChange = 0x090C;

uint16_t ReadU16(std::span<const uint8_t> bytes) {
  return static_cast<uint16_t>((bytes[0] << 8) | bytes[1]);
}

}  // namespace

void RdmnetDevices::OnGateways(const std::set<rdm::Uid>& gateways,
                               absl::Time now) {
  ++changes_;
  std::erase_if(gateways_, [&](const auto& entry) {
    return !gateways.contains(entry.first);
  });
  for (const rdm::Uid& uid : gateways) {
    if (gateways_.size() >= kMaxGateways) break;
    gateways_.try_emplace(uid, Gateway{.last_seen = now, .endpoints = {}});
  }
}

bool RdmnetDevices::OnAnswer(const rdmnet::Answer& answer, absl::Time now) {
  if (answer.pid != kEndpointList && answer.pid != kEndpointListChange &&
      answer.pid != kEndpointResponders &&
      answer.pid != kEndpointResponderListChange) {
    return false;
  }
  const auto found = gateways_.find(answer.gateway);
  if (found == gateways_.end()) return true;
  ++changes_;
  Gateway& gateway = found->second;
  const std::span<const uint8_t> data = answer.data;

  if (answer.pid == kEndpointListChange) {
    gateway.next_ask = now;
  } else if (answer.pid == kEndpointList) {
    // A device without endpoints refuses the question.
    std::map<uint16_t, Table> endpoints;
    // [u32 change number], then for each: [u16 endpoint][u8 type]
    for (size_t i = 4; !answer.nack && i + 3 <= data.size() &&
                       endpoints.size() < kMaxEndpoints;
         i += 3) {
      const uint16_t id = ReadU16(data.subspan(i));
      if (id == rdmnet::kRootEndpoint) continue;
      const auto known = gateway.endpoints.find(id);
      endpoints[id] = known == gateway.endpoints.end()
                          ? Table{.uids = {}, .last_seen = now}
                          : std::move(known->second);
    }
    gateway.endpoints = std::move(endpoints);
    gateway.next_ask = now + kAskInterval;
  } else if (!answer.nack && data.size() >= 2) {
    // Both begin with the endpoint: [u16 endpoint][u32 change number]...
    const auto endpoint = gateway.endpoints.find(ReadU16(data));
    if (endpoint == gateway.endpoints.end()) return true;
    Table& table = endpoint->second;
    if (answer.pid == kEndpointResponderListChange) {
      table.next_ask = now;
      return true;
    }
    table.uids.clear();
    size_t others = 0;
    for (const auto& [uid, each] : gateways_) {
      for (const auto& [id, other] : each.endpoints) {
        others += other.uids.size();
      }
    }
    const size_t max = max_devices_.Get();
    const size_t room = std::min(kMaxDevices, max > others ? max - others : 0);
    if (room * 6 + 6 < data.size()) {
      LOG_EVERY_N_SEC(WARNING, 5) << "RDMnet: devices over the limit of " << max
                                  << " left out (/limits/rdm_devices)";
    }
    for (size_t i = 6; i + 6 <= data.size() && table.uids.size() < room;
         i += 6) {
      std::array<uint8_t, 6> uid{};
      std::ranges::copy(data.subspan(i, 6), uid.begin());
      table.uids.push_back(rdm::UidFromBytes(uid));
    }
    table.last_seen = now;
    table.next_ask = now + kAskInterval;
  }
  return true;
}

absl::Time RdmnetDevices::Tick(absl::Time now) {
  absl::Time next = absl::InfiniteFuture();
  for (auto& [uid, gateway] : gateways_) {
    const auto ask = [&, &uid = uid](absl::Time& due, uint16_t pid,
                                     std::vector<uint8_t> data) {
      if (due <= now) {
        due = now + kAskAgain;
        send_(
            {.gateway = uid, .uid = uid, .pid = pid, .data = std::move(data)});
      }
      next = std::min(next, due);
    };
    ask(gateway.next_ask, kEndpointList, {});
    for (auto& [id, table] : gateway.endpoints) {
      ask(table.next_ask, kEndpointResponders,
          {static_cast<uint8_t>(id >> 8), static_cast<uint8_t>(id)});
    }
  }
  return next;
}

std::vector<RdmDevice> RdmnetDevices::List() const {
  std::vector<RdmDevice> list;
  for (const auto& [gateway_uid, gateway] : gateways_) {
    list.push_back({.uid = gateway_uid,
                    .port = RdmnetPort{.gateway = gateway_uid,
                                       .endpoint = rdmnet::kRootEndpoint},
                    .last_seen = gateway.last_seen});
    for (const auto& [id, table] : gateway.endpoints) {
      for (const rdm::Uid& uid : table.uids) {
        list.push_back(
            {.uid = uid,
             .port = RdmnetPort{.gateway = gateway_uid, .endpoint = id},
             .last_seen = table.last_seen});
      }
    }
  }
  std::ranges::stable_sort(list, {}, &RdmDevice::uid);
  return list;
}

}  // namespace wsc_server

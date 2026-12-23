#include "src/outputs/sacn/sacn_sources.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <string>
#include <utility>

#include "absl/container/flat_hash_map.h"
#include "absl/log/log.h"
#include "absl/time/time.h"
#include "src/common/config_error.h"
#include "src/common/host_port.h"
#include "src/e131/e131.h"
#include "src/platform/ip_address.h"

namespace wsc_server {

using config::Json;

void SacnSources::OnPacket(const e131::DiscoveryPacket& packet,
                           const Ipv4Address& from, absl::Time now) {
  Tick(now);
  if (!sources_.contains(packet.cid) && sources_.size() >= max_sources_.Get()) {
    LOG_EVERY_N_SEC(WARNING, 60)
        << "sACN: " << max_sources_.Get() << " sources heard already; "
        << ToString(from) << " is left out (/limits/sacn_discovered)";
    return;
  }
  Source& source =
      sources_
          .try_emplace(packet.cid,
                       Source{.ip = from, .pages = {}, .last_seen = now})
          .first->second;
  source.last_seen = now;
  std::erase_if(source.pages, [&packet](const auto& page) {
    return page.first > packet.last_page;
  });
  if (packet.page > packet.last_page || packet.page >= kMaxPages) return;
  source.pages[packet.page] = packet.universes;
  if (source.pages.size() <
      std::min<size_t>(size_t{packet.last_page} + 1, kMaxPages)) {
    return;
  }
  std::set<uint16_t> universes;
  for (const auto& [number, page] : source.pages) {
    universes.insert(page.begin(), page.end());
  }
  Json details = {{"universes", universes}};
  if (packet.last_page >= kMaxPages) details["more_universes"] = true;
  devices_.Put({.id = packet.cid.ToString(),
                .name = std::string(packet.source_name),
                .address = {{"ip", ToString(source.ip)}},
                .details = std::move(details)});
}

absl::Time SacnSources::Tick(absl::Time now) {
  absl::Time next = absl::InfiniteFuture();
  absl::erase_if(sources_, [&](const auto& entry) {
    const absl::Time end = entry.second.last_seen + kTimeout;
    if (now >= end) {
      devices_.Remove(entry.first.ToString());
      return true;
    }
    next = std::min(next, end);
    return false;
  });
  return next;
}

}  // namespace wsc_server

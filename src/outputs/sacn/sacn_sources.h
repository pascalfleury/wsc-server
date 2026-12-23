#ifndef WSC_SERVER_SRC_OUTPUTS_SACN_SACN_SOURCES_H_
#define WSC_SERVER_SRC_OUTPUTS_SACN_SACN_SOURCES_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/time/time.h"
#include "libwsc_server/value.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"
#include "src/outputs/device_table.h"
#include "src/platform/ip_address.h"

namespace wsc_server {

// The sACN sources on the network, from their universe discovery packets
// (E1.31 section 4.3), into a DeviceTable: name, address and the universes
// they send. Pure logic: the caller supplies the time and runs Tick(). Not
// thread-safe: lives on a strand.
class SacnSources {
 public:
  // Sources send their list every 10 s.
  static constexpr absl::Duration kTimeout = absl::Seconds(25);
  // shortcut: 2048 universes of a source are listed, which keeps an entry far
  // below the size of an answer; list ranges once a source sends more.
  static constexpr uint8_t kMaxPages = 4;

  // Anybody on the network can send: one more than `max_sources` is left out
  // until another falls silent. `devices` must outlive this.
  SacnSources(Live<size_t> max_sources, DeviceTable& devices)
      : max_sources_(max_sources), devices_(devices) {}

  // A page of the list of the source at `from`; the table gets the source
  // once all pages came.
  void OnPacket(const e131::DiscoveryPacket& packet, const Ipv4Address& from,
                absl::Time now);
  // Forgets the silent sources; returns the next deadline.
  absl::Time Tick(absl::Time now);

 private:
  struct Source {
    // The first one it was heard at: a source on several networks sends on
    // each, and must not seem to move all the time.
    Ipv4Address ip;
    std::map<uint8_t, std::vector<uint16_t>> pages;
    absl::Time last_seen;
  };

  const Live<size_t> max_sources_;
  DeviceTable& devices_;
  absl::flat_hash_map<Uuid, Source> sources_;  // by CID
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_SACN_SACN_SOURCES_H_

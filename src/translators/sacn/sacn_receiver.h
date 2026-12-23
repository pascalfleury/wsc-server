#ifndef WSC_SERVER_SRC_TRANSLATORS_SACN_SACN_RECEIVER_H_
#define WSC_SERVER_SRC_TRANSLATORS_SACN_SACN_RECEIVER_H_

#include <cstddef>
#include <cstdint>
#include <span>

#include "absl/container/flat_hash_map.h"
#include "absl/container/flat_hash_set.h"
#include "absl/time/time.h"
#include "libwsc_server/value.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"
#include "src/shaping/universe_merge.h"

namespace wsc_server {

// Where SacnReceiver hands on each universe it resolved.
class SacnUniverseSink {
 public:
  virtual ~SacnUniverseSink() = default;
  // The universe's current levels, from channel 1, and its winning priority.
  virtual void OnUniverse(uint16_t universe, uint8_t priority,
                          std::span<const uint8_t> slots) = 0;
  // The universe's last source is gone (lost or terminated).
  virtual void OnUniverseLost(uint16_t universe) = 0;
  // A data packet names a synchronisation address not seen before: its
  // multicast group must be joined to receive the sync packets.
  virtual void OnSyncAddress(uint16_t sync_address) = 0;
};

// Resolves E1.31 semantics for the configured universes (F-31): the highest
// priority source wins, equal priorities merge HTP; out-of-order and preview
// packets are dropped; a source is lost after 2.5 s or when it terminates the
// stream; synchronised data is held until its sync packet. Pure logic: the
// caller supplies datagrams and time. Not thread-safe: lives on a strand.
class SacnReceiver {
 public:
  // E1.31 E131_NETWORK_DATA_LOSS_TIMEOUT.
  static constexpr absl::Duration kLossTimeout = absl::Milliseconds(2500);

  // Packets from `own_cids` (the server's own sACN outputs) are ignored, so
  // an output on an input universe cannot loop back. Each universe takes
  // `max_sources` at once; packets from one more are dropped.
  SacnReceiver(std::span<const uint16_t> universes,
               absl::flat_hash_set<Uuid> own_cids, Live<size_t> max_sources,
               SacnUniverseSink& sink);

  // Handles one received datagram; anything that is not a usable E1.31
  // packet for a configured universe is dropped.
  void OnDatagram(std::span<const uint8_t> datagram, absl::Time now);

  // Drops lost sources and releases held data whose sync stopped; returns
  // when to call it next (InfiniteFuture when nothing is pending).
  absl::Time Tick(absl::Time now);

 private:
  struct Source {
    SourceId id;
    uint8_t sequence;
    absl::Time last_seen;
    size_t slots = 0;  // the most it has sent in a packet
  };
  struct Universe {
    explicit Universe(Live<size_t> max_sources)
        : merge({.arbitration = Arbitration::kPriorityHtp,
                 .max_sources = max_sources,
                 .partial_dmx = true,
                 .ranges = {}}) {}

    absl::flat_hash_map<Uuid, Source> sources;
    UniverseMerge merge;
    uint16_t held_for = 0;  // sync address the latest data waits for; 0: none
  };
  struct SyncState {
    absl::Time last_seen = absl::InfinitePast();
    bool forced = false;  // Force_Synchronization of the latest data packet
  };

  void OnData(const e131::DataPacket& packet, absl::Time now);
  void OnSync(const e131::SyncPacket& packet, absl::Time now);
  // True when data for `sync_address` must wait for its sync packet.
  [[nodiscard]] bool Holds(uint16_t sync_address, absl::Time now) const;
  // After sources left: emits the new merge, or reports the universe lost.
  void Changed(uint16_t number, Universe& universe);
  void Emit(uint16_t number, Universe& universe);

  absl::flat_hash_map<uint16_t, Universe> universes_;
  absl::flat_hash_map<uint16_t, SyncState> syncs_;
  absl::flat_hash_set<Uuid> own_cids_;
  SacnUniverseSink& sink_;
  uint64_t last_source_ = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_TRANSLATORS_SACN_SACN_RECEIVER_H_

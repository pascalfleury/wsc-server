#include "src/translators/sacn/sacn_receiver.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <utility>
#include <variant>

#include "absl/container/flat_hash_map.h"
#include "absl/container/flat_hash_set.h"
#include "absl/time/time.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"
#include "src/shaping/universe_buffer.h"
#include "src/shaping/universe_merge.h"

namespace wsc_server {
namespace {

// E1.31 section 6.7.2: a packet up to 19 behind the last one is out of order.
bool OutOfOrder(uint8_t last, uint8_t next) {
  const auto diff = static_cast<int8_t>(next - last);
  return diff <= 0 && diff > -20;
}

}  // namespace

SacnReceiver::SacnReceiver(std::span<const uint16_t> universes,
                           absl::flat_hash_set<Uuid> own_cids,
                           Live<size_t> max_sources, SacnUniverseSink& sink)
    : own_cids_(std::move(own_cids)), sink_(sink) {
  for (const uint16_t universe : universes) {
    universes_.try_emplace(universe, max_sources);
  }
}

void SacnReceiver::OnDatagram(std::span<const uint8_t> datagram,
                              absl::Time now) {
  const auto packet = e131::Decode(datagram);
  if (!packet.ok()) return;
  if (const auto* data = std::get_if<e131::DataPacket>(&*packet)) {
    OnData(*data, now);
  } else if (const auto* sync = std::get_if<e131::SyncPacket>(&*packet)) {
    OnSync(*sync, now);
  }  // universe discovery: SacnDiscovery
}

void SacnReceiver::OnData(const e131::DataPacket& packet, absl::Time now) {
  const auto found = universes_.find(packet.universe);
  if (found == universes_.end() || own_cids_.contains(packet.cid) ||
      (packet.options & e131::kOptionPreview) != 0) {
    return;
  }
  Universe& universe = found->second;
  const auto [it, inserted] = universe.sources.try_emplace(
      packet.cid, Source{.id = SourceId{++last_source_},
                         .sequence = packet.sequence,
                         .last_seen = now});
  Source& source = it->second;
  if (!inserted) {
    if (OutOfOrder(source.sequence, packet.sequence)) return;
    source.sequence = packet.sequence;
    source.last_seen = now;
  }
  if ((packet.options & e131::kOptionStreamTerminated) != 0) {
    // Section 6.2.6: its data is ignored, and the source is gone at once.
    universe.merge.Remove(source.id);
    universe.sources.erase(it);
    Changed(packet.universe, universe);
    return;
  }
  // Channels that the source no longer sends go to 0: this merge, and those of
  // the outputs, would keep their last levels.
  std::array<uint8_t, UniverseBuffer::kChannels> padded{};
  std::span<const uint8_t> slots = packet.slots;
  if (slots.size() < source.slots) {
    std::ranges::copy(slots, padded.begin());
    slots = std::span(padded).first(source.slots);
  }
  source.slots = slots.size();
  if (!universe.merge.Apply(source.id, packet.priority, 1, slots).ok()) {
    if (inserted) universe.sources.erase(it);  // too many sources
    return;
  }
  const uint16_t sync = packet.sync_address;
  if (sync != 0) {
    const auto [state, added] = syncs_.try_emplace(sync);
    if (added) sink_.OnSyncAddress(sync);
    state->second.forced = (packet.options & e131::kOptionForceSync) != 0;
  }
  if (sync != 0 && Holds(sync, now)) {
    universe.held_for = sync;
    return;
  }
  universe.held_for = 0;
  Emit(packet.universe, universe);
}

void SacnReceiver::OnSync(const e131::SyncPacket& packet, absl::Time now) {
  if (own_cids_.contains(packet.cid)) return;
  const auto sync = syncs_.find(packet.sync_address);
  if (sync == syncs_.end()) return;  // no data named it: not ours
  sync->second.last_seen = now;
  for (auto& [number, universe] : universes_) {
    if (universe.held_for == packet.sync_address) {
      universe.held_for = 0;
      Emit(number, universe);
    }
  }
}

bool SacnReceiver::Holds(uint16_t sync_address, absl::Time now) const {
  const auto it = syncs_.find(sync_address);
  if (it == syncs_.end()) return false;
  const SyncState& state = it->second;
  // Section 6.2.4.1: no sync packet seen yet means process at once; sync
  // packets that stopped mean the same, unless the source forces sync.
  if (state.last_seen == absl::InfinitePast()) return false;
  return now - state.last_seen <= kLossTimeout || state.forced;
}

absl::Time SacnReceiver::Tick(absl::Time now) {
  absl::Time next = absl::InfiniteFuture();
  for (auto& [number, universe] : universes_) {
    const size_t lost = absl::erase_if(universe.sources, [&](const auto& kv) {
      if (now - kv.second.last_seen <= kLossTimeout) return false;
      universe.merge.Remove(kv.second.id);
      return true;
    });
    if (lost > 0) Changed(number, universe);
    for (const auto& [cid, source] : universe.sources) {
      next = std::min(next, source.last_seen + kLossTimeout);
    }
    if (universe.held_for == 0) continue;
    if (!Holds(universe.held_for, now)) {
      universe.held_for = 0;
      Emit(number, universe);
    } else if (!syncs_.at(universe.held_for).forced) {
      next =
          std::min(next, syncs_.at(universe.held_for).last_seen + kLossTimeout);
    }
  }
  // Loss is "longer than" the timeout: due just after the deadline.
  return next + absl::Nanoseconds(1);
}

void SacnReceiver::Changed(uint16_t number, Universe& universe) {
  if (!universe.merge.empty()) {
    Emit(number, universe);
    return;
  }
  universe.held_for = 0;
  sink_.OnUniverseLost(number);
}

void SacnReceiver::Emit(uint16_t number, Universe& universe) {
  const UniverseFrame frame = universe.merge.Merged();
  sink_.OnUniverse(number, universe.merge.priority(), frame.channels());
}

}  // namespace wsc_server

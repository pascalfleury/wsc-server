#include "src/outputs/sacn/sacn_streams.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "src/e131/e131.h"

namespace wsc_server {

using wsc::Invalid;

Uuid SacnCid(const Uuid& server_id, std::string_view output_id) {
  return Uuid::FromName(server_id, absl::StrCat("sacn-output/", output_id));
}

absl::Status SacnStreams::Apply(SourceId source, const wsc::Packet& packet) {
  const auto* channels = std::get_if<wsc::StreamChannels>(&packet.body);
  if (channels == nullptr || !packet.transport) {
    return Invalid("sACN carries only STREAM_CHANNELS with a transport");
  }
  const wsc::TransportDescriptor& td = *packet.transport;
  if (channels->universe < e131::kMinUniverse ||
      channels->universe > e131::kMaxUniverse) {
    return Invalid(absl::StrCat("sACN universe ", channels->universe,
                                " is not in ", e131::kMinUniverse, "-",
                                e131::kMaxUniverse));
  }

  Key key{.destination = {}, .universe = channels->universe};
  if ((packet.header.flags & wsc::flags::kMulticast) != 0) {
    key.destination = {.address = e131::MulticastAddress(channels->universe),
                       .port = e131::kPort};
  } else if (td.addr_type == wsc::AddrType::kIpv4) {
    key.destination = EndpointOf(td.addr_data, e131::kPort);
  } else {
    return Invalid("sACN needs an IPv4 address or the MC flag");
  }

  const uint8_t priority = wsc::PriorityOf(td).value_or(e131::kDefaultPriority);
  if (priority > e131::kMaxPriority) {
    return Invalid(absl::StrCat("sACN priority ", priority, " is not in 0-",
                                e131::kMaxPriority));
  }

  auto it = streams_.find(key);
  const bool inserted = it == streams_.end();
  if (inserted && streams_.size() >= config_.max_streams.Get()) {
    return wsc::Error(wsc::ErrorCode::kConfigError,
                      absl::StrCat("already ", config_.max_streams.Get(),
                                   " streams (/limits/streams)"));
  }
  if (inserted) {
    it = streams_
             .try_emplace(key, config_.stream,
                          StreamName{.output = std::string(kName),
                                     .where = ToString(key.destination),
                                     .universe = key.universe},
                          CountersFor(key))
             .first;
  }
  if (absl::Status status = it->second.universe.Apply(
          source, priority, channels->start_channel, channels->values);
      !status.ok()) {
    if (inserted) streams_.erase(it);  // no stream for a rejected first slice
    return status;
  }
  return absl::OkStatus();
}

void SacnStreams::Remove(SourceId source) {
  absl::erase_if(streams_, [&](auto& entry) {
    auto& [key, stream] = entry;
    if (stream.universe.Remove(source) != UniverseStream::Removal::kReleased) {
      return false;
    }
    // E1.31 section 6.2.6: three packets with Stream_Terminated set.
    for (int i = 0; i < 3; ++i) {
      Send(key, stream, stream.last_sent, e131::kOptionStreamTerminated);
    }
    return true;
  });
}

absl::Time SacnStreams::Tick(absl::Time now) {
  absl::Time next = absl::InfiniteFuture();
  for (auto& [key, stream] : streams_) {
    if (const UniverseFrame* frame = stream.universe.Poll(now)) {
      stream.last_sent = *frame;
      Send(key, stream, *frame, 0);
    }
    next = std::min(next, stream.universe.NextDeadline());
  }
  return std::min(next, Announce(now));
}

absl::Time SacnStreams::Announce(absl::Time now) {
  if (streams_.empty()) return announce_at_ = absl::InfiniteFuture();
  // The first list waits too, so that a console that starts has set them all.
  if (announce_at_ == absl::InfiniteFuture()) {
    return announce_at_ = now + kAnnounceInterval;
  }
  if (now < announce_at_) return announce_at_;
  announce_at_ = now + kAnnounceInterval;
  // As ETC's library does, without the universes sent only by unicast: a
  // receiver that joins their group hears nothing.
  std::set<uint16_t> multicast;
  for (const auto& [key, stream] : streams_) {
    if (key.destination.address == e131::MulticastAddress(key.universe)) {
      multicast.insert(key.universe);
    }
  }
  const std::vector<uint16_t> universes(multicast.begin(), multicast.end());
  const size_t pages = (universes.size() + e131::kMaxUniversesPerPage - 1) /
                       e131::kMaxUniversesPerPage;
  for (size_t page = 0; page < pages; ++page) {
    const std::span<const uint16_t> rest =
        std::span(universes).subspan(page * e131::kMaxUniversesPerPage);
    const std::span<const uint16_t> part =
        rest.first(std::min(rest.size(), e131::kMaxUniversesPerPage));
    SendDatagram(
        {.address = e131::MulticastAddress(e131::kDiscoveryUniverse),
         .port = e131::kPort},
        e131::kDiscoveryUniverse,
        e131::EncodeDiscovery({.cid = config_.cid,
                               .source_name = config_.source_name,
                               .page = static_cast<uint8_t>(page),
                               .last_page = static_cast<uint8_t>(pages - 1),
                               .universes = {part.begin(), part.end()}},
                              packet_));
  }
  return announce_at_;
}

void SacnStreams::Send(const Key& key, Stream& stream,
                       const UniverseFrame& frame, uint8_t options) {
  const absl::StatusOr<size_t> size =
      e131::Encode({.cid = config_.cid,
                    .source_name = config_.source_name,
                    .priority = stream.universe.priority(),
                    .sync_address = 0,
                    .sequence = stream.sequence++,
                    .options = options,
                    .universe = key.universe,
                    .slots = frame.channels()},
                   packet_);
  SendDatagram(key.destination, key.universe, size);
}

void SacnStreams::SendDatagram(const Ipv4Endpoint& to, uint16_t universe,
                               const absl::StatusOr<size_t>& size) {
  absl::Status status = size.status();
  if (size.ok()) {
    status = sender_.Send(to, std::span(packet_).first(*size));
  }
  if (!status.ok()) {
    send_errors_.Add();
    LOG_EVERY_N_SEC(WARNING, 5)
        << "sACN universe " << universe << ": " << status;
  }
}

std::vector<UniverseStream*> SacnStreams::Universes() {
  std::vector<UniverseStream*> universes;
  universes.reserve(streams_.size());
  for (auto& [key, stream] : streams_) universes.push_back(&stream.universe);
  return universes;
}

StreamCounters SacnStreams::CountersFor(const Key& key) {
  return metrics_.Stream(
      {"outputs", std::string(kName), "streams"},
      {ToString(key.destination), absl::StrCat(key.universe)});
}

}  // namespace wsc_server

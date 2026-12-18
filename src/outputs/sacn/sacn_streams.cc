#include "src/outputs/sacn/sacn_streams.h"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>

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
namespace {

absl::Status Invalid(std::string_view message) {
  return wsc::Error(wsc::ErrorCode::kValidationFailed, message);
}

}  // namespace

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
    const std::span<const uint8_t> a = td.addr_data;  // [ip x4][port]
    key.destination = {.address = {a[0], a[1], a[2], a[3]},
                       .port = static_cast<uint16_t>((a[4] << 8) | a[5])};
    if (key.destination.port == 0) key.destination.port = e131::kPort;
  } else {
    return Invalid("sACN needs an IPv4 address or the MC flag");
  }

  uint8_t priority = e131::kDefaultPriority;
  for (const wsc::Param& param : td.params) {
    if (param.key == wsc::ParamKey::kPriority && param.value.size() == 1) {
      priority = param.value[0];
    }
  }
  if (priority > e131::kMaxPriority) {
    return Invalid(absl::StrCat("sACN priority ", priority, " is not in 0-",
                                e131::kMaxPriority));
  }

  auto it = streams_.find(key);
  const bool inserted = it == streams_.end();
  if (inserted && streams_.size() >= config_.max_streams) {
    return wsc::Error(wsc::ErrorCode::kConfigError,
                      absl::StrCat("already ", config_.max_streams,
                                   " streams (/limits/streams)"));
  }
  if (inserted) {
    it = streams_
             .try_emplace(key, config_.stream, key.universe, CountersFor(key))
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
  return next;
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
  absl::Status status = size.status();
  if (size.ok()) {
    status = sender_.Send(key.destination, std::span(packet_).first(*size));
  }
  if (!status.ok()) {
    send_errors_.Add();
    LOG_EVERY_N_SEC(WARNING, 5)
        << "sACN universe " << key.universe << ": " << status;
  }
}

std::vector<NamedStream> SacnStreams::Named() {
  std::vector<NamedStream> named;
  for (auto& [key, stream] : streams_) {
    named.push_back({.where = ToString(key.destination),
                     .universe = key.universe,
                     .stream = &stream.universe});
  }
  return named;
}

StreamCounters SacnStreams::CountersFor(const Key& key) {
  return metrics_.Stream({"outputs", std::string(kName), "streams",
                          ToString(key.destination),
                          absl::StrCat(key.universe)});
}

}  // namespace wsc_server

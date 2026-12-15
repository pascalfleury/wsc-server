#include "src/outputs/osc/osc_streams.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/ascii.h"
#include "absl/strings/str_cat.h"
#include "absl/time/time.h"
#include "libwsc/address.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/status_macros.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "src/osc/osc.h"

namespace wsc_server {
namespace {

// How long an unused parameter is remembered.
constexpr absl::Duration kForgetAfter = absl::Minutes(1);

absl::Status Invalid(std::string_view message) {
  return wsc::Error(wsc::ErrorCode::kValidationFailed, message);
}

// MOTION and ENV targets move or burn something: one source at a time, and
// never without a loss action (F-26, F-29).
bool IsMachine(const wsc::Segments& address) {
  return !address.empty() &&
         address.front().kind == wsc::Segment::Kind::kToken &&
         (address.front().token == wsc::token::kMotion ||
          address.front().token == wsc::token::kEnv);
}

// The address in dot notation as an OSC path.
absl::Status AppendFallbackPath(const wsc::Segments& address,
                                std::string& path) {
  for (const wsc::Segment& segment : address) {
    path += '/';
    wsc::AppendText(segment, path);
  }
  if (path.empty() || !osc::IsAddressText(path)) {
    return Invalid("the address has characters that OSC does not allow");
  }
  return absl::OkStatus();
}

}  // namespace

OscStreams::OscStreams(Config config, DatagramSender& sender, Metrics& metrics)
    : config_(std::move(config)),
      sender_(sender),
      param_counters_(
          metrics.Stream({"outputs", std::string(kName), "params"})),
      cues_sent_(metrics.At({"outputs", std::string(kName), "cues", "sent"})),
      send_errors_(metrics.At({"outputs", std::string(kName), "send_errors"})) {
}

absl::Status OscStreams::Apply(SourceId source, const wsc::Packet& packet) {
  const auto* cue = std::get_if<wsc::ControlCue>(&packet.body);
  const auto* param = std::get_if<wsc::ControlParam>(&packet.body);
  if ((cue == nullptr && param == nullptr) || !packet.transport) {
    return Invalid(
        "OSC carries only CONTROL_CUE and CONTROL_PARAM with a transport");
  }
  const wsc::TransportDescriptor& td = *packet.transport;
  if (td.addr_type != wsc::AddrType::kIpv4) {
    return Invalid("OSC needs an IPv4 address");
  }
  const std::span<const uint8_t> a = td.addr_data;  // [ip x4][port]
  Ipv4Endpoint to = {.address = {a[0], a[1], a[2], a[3]},
                     .port = static_cast<uint16_t>((a[4] << 8) | a[5])};
  if (to.port == 0) to.port = osc::kPort;
  if ((packet.header.flags & wsc::flags::kMulticast) != 0) {  // F-17
    LOG_EVERY_N_SEC(WARNING, 5)
        << "OSC has no multicast, sent to " << ToString(to) << " instead";
  }
  const absl::StatusOr<wsc::Segments> address =
      wsc::ParseAddress(cue != nullptr ? cue->address : param->address);
  if (!address.ok()) return address.status();
  return cue != nullptr ? ApplyCue(to, *cue, *address)
                        : ApplyParam(source, to, *param, *address);
}

std::optional<OscStreams::Found> OscStreams::Find(
    const Ipv4Endpoint& to, const wsc::Segments& address,
    std::optional<wsc::CueAction> action) const {
  for (const OscMapping& mapping : config_.map) {
    if (mapping.cue != action.has_value()) continue;
    if (mapping.action && mapping.action != action) continue;
    if (mapping.destination && mapping.destination != to) continue;
    if (auto indices = mapping.address.Match(address)) {
      return Found{.mapping = &mapping, .indices = *std::move(indices)};
    }
  }
  return std::nullopt;
}

absl::Status OscStreams::ApplyCue(const Ipv4Endpoint& to,
                                  const wsc::ControlCue& cue,
                                  const wsc::Segments& address) {
  const std::string_view action = ActionName(cue.action);
  if (action.empty()) return Invalid("unknown cue action");
  std::string path;
  if (const std::optional<Found> found = Find(to, address, cue.action)) {
    AppendOscPath(found->mapping->path, found->indices, action, path);
  } else {
    RETURN_IF_ERROR(AppendFallbackPath(address, path));
    // As the upstream server does: without it a STOP would look like a GO.
    absl::StrAppend(&path, "/", absl::AsciiStrToUpper(action));
  }
  cues_.push_back({.destination = to, .path = std::move(path)});
  return absl::OkStatus();
}

absl::Status OscStreams::ApplyParam(SourceId source, const Ipv4Endpoint& to,
                                    const wsc::ControlParam& param,
                                    const wsc::Segments& address) {
  const std::optional<Found> found = Find(to, address, std::nullopt);
  const OscMapping* mapping = found ? found->mapping : nullptr;
  const OscLoss* on_loss =
      mapping != nullptr && mapping->on_loss ? &*mapping->on_loss : nullptr;
  if (IsMachine(address) && on_loss == nullptr) {
    return wsc::Error(wsc::ErrorCode::kConfigError,
                      "a motion or env parameter needs an entry with on_loss "
                      "in /outputs/osc/map");
  }
  path_.clear();
  if (found) {
    AppendOscPath(mapping->path, found->indices, {}, path_);
  } else {
    RETURN_IF_ERROR(AppendFallbackPath(address, path_));
  }
  absl::StatusOr<osc::Argument> argument =
      ToArgument(param, mapping != nullptr ? mapping->type : std::nullopt);
  if (!argument.ok()) return argument.status();

  auto it = params_.find(KeyView(to, path_));
  if (it == params_.end()) {
    it = params_
             .try_emplace(
                 Key{.destination = to, .path = path_},
                 Param{.slot = StreamSlot<osc::Argument>(
                           {.min_send_interval = config_.min_send_interval,
                            .keepalive_interval = absl::ZeroDuration()},
                           param_counters_),
                       .owner = std::nullopt,
                       .on_loss = nullptr})
             .first;
  }
  Param& stream = it->second;
  if (stream.owner && *stream.owner != source) {
    return wsc::Error(wsc::ErrorCode::kConfigError,
                      "another source controls this parameter");
  }
  if (on_loss != nullptr) {
    stream.owner = source;
    stream.on_loss = on_loss;
  }
  stream.slot.Update(*std::move(argument));
  return absl::OkStatus();
}

void OscStreams::Remove(SourceId source) {
  for (auto& [key, param] : params_) {
    if (param.owner != source) continue;
    param.owner = std::nullopt;
    if (param.on_loss->safe_value) {
      param.slot.Update(*param.on_loss->safe_value);
    }
  }
}

absl::Time OscStreams::Tick(absl::Time now) {
  for (const Cue& cue : cues_) {
    // What the console set before the cue arrives before it.
    for (auto it = params_.lower_bound(KeyView(cue.destination, ""));
         it != params_.end() && it->first.destination == cue.destination;
         ++it) {
      if (const osc::Argument* value = it->second.slot.Flush(now)) {
        Send(cue.destination, it->first.path, *value);
      }
    }
    Send(cue.destination, cue.path, std::nullopt);
    cues_sent_.Add();
  }
  cues_.clear();

  absl::Time next = absl::InfiniteFuture();
  for (auto it = params_.begin(); it != params_.end();) {
    Param& param = it->second;
    if (const osc::Argument* value = param.slot.Poll(now)) {
      Send(it->first.destination, it->first.path, *value);
    }
    const absl::Time due = param.slot.NextDeadline();
    if (due == absl::InfiniteFuture() && !param.owner &&
        now - param.slot.last_sent() > kForgetAfter) {
      it = params_.erase(it);
      continue;
    }
    next = std::min(next, due);
    ++it;
  }
  return next;
}

void OscStreams::Send(const Ipv4Endpoint& to, std::string_view path,
                      const std::optional<osc::Argument>& argument) {
  osc::Encode(path, argument, datagram_);
  if (const absl::Status status = sender_.Send(to, datagram_); !status.ok()) {
    send_errors_.Add();
    LOG_EVERY_N_SEC(WARNING, 5) << "OSC " << path << ": " << status;
  }
}

}  // namespace wsc_server

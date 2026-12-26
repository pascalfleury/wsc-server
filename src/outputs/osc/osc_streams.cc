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
#include "src/outputs/target_map.h"

namespace wsc_server {

using wsc::Invalid;

namespace {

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
      params_(config_.rates,
              metrics.Stream({"outputs", std::string(kName), "params"}),
              config_.max_streams),
      cues_(config_.rates.min_send_interval, config_.max_streams),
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
  const Ipv4Endpoint to = EndpointOf(td.addr_data, osc::kPort);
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
  return FindMapping(config_.map, address, action,
                     [&](const OscMapping& mapping) {
                       return !mapping.destination || mapping.destination == to;
                     });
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
  return cues_.Push(to, std::move(path));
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

  return params_.Update(source, KeyView(to, path_), *std::move(argument),
                        on_loss);
}

void OscStreams::Remove(SourceId source) { params_.Remove(source); }

absl::Time OscStreams::Tick(absl::Time now) {
  const auto send = [this](const Key& key, const osc::Argument& value) {
    Send(key.destination, key.path, value);
  };
  // UDP never waits for the device.
  const auto ready_at = [](const auto& /*to*/) { return absl::InfinitePast(); };
  absl::Time next = cues_.Poll(
      now, ready_at, [&](const Ipv4Endpoint& to, const std::string& path) {
        // What the console set before the cue arrives before it.
        params_.Flush(
            now, KeyView(to, ""),
            [&to](const Key& key) { return key.destination == to; }, send);
        Send(to, path, std::nullopt);
        cues_sent_.Add();
      });
  next = std::min(next, params_.Poll(now, ready_at, send));
  return params_.size() > 0 ? std::min(next, now + kLookAgain) : next;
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

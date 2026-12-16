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
namespace {

absl::Status Invalid(std::string_view message) {
  return wsc::Error(wsc::ErrorCode::kValidationFailed, message);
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
      params_(config_.min_send_interval,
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

  return params_.Update(source, KeyView(to, path_), *std::move(argument),
                        on_loss);
}

void OscStreams::Remove(SourceId source) { params_.Remove(source); }

absl::Time OscStreams::Tick(absl::Time now) {
  const auto send = [this](const Key& key, const osc::Argument& value) {
    Send(key.destination, key.path, value);
  };
  for (const Cue& cue : cues_) {
    // What the console set before the cue arrives before it.
    params_.Flush(
        now, KeyView(cue.destination, ""),
        [&cue](const Key& key) { return key.destination == cue.destination; },
        send);
    Send(cue.destination, cue.path, std::nullopt);
    cues_sent_.Add();
  }
  cues_.clear();
  // UDP never waits for the device.
  return params_.Poll(
      now, [](const Key&) { return absl::InfinitePast(); }, send);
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

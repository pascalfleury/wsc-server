#include "src/translators/sacn/sacn_to_wsc.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/frame.h"
#include "src/e131/e131.h"
#include "src/routing/message.h"

namespace wsc_server {
namespace {

// Header, an IPv4 descriptor with PRIORITY, and a full universe fit easily.
constexpr size_t kMaxPacketSize = 1024;

absl::StatusOr<uint16_t> ParseUniverse(std::string_view text) {
  uint32_t universe = 0;
  if (!absl::SimpleAtoi(text, &universe) || universe < e131::kMinUniverse ||
      universe > e131::kMaxUniverse) {
    return absl::InvalidArgumentError(
        absl::StrCat("universe \"", text, "\" is not in ", e131::kMinUniverse,
                     "-", e131::kMaxUniverse));
  }
  return static_cast<uint16_t>(universe);
}

}  // namespace

absl::StatusOr<SacnInputRoute> ParseSacnInputRoute(std::string_view text) {
  const std::pair<std::string_view, std::string_view> route_dest =
      absl::StrSplit(text, absl::MaxSplits('@', 1));
  const std::vector<std::string_view> universes =
      absl::StrSplit(route_dest.first, ':');
  if (universes.size() != 2) {
    return absl::InvalidArgumentError(absl::StrCat(
        "sACN input route \"", text, "\" is not <in>:<out>[@a.b.c.d[:port]]"));
  }
  const absl::StatusOr<uint16_t> in = ParseUniverse(universes[0]);
  if (!in.ok()) return in.status();
  const absl::StatusOr<uint16_t> out = ParseUniverse(universes[1]);
  if (!out.ok()) return out.status();
  SacnInputRoute route{.input_universe = *in,
                       .output_universe = *out,
                       .protocol = wsc::Protocol::kSacn,
                       .iface = wsc::Iface::kUdp,
                       .addr_type = wsc::AddrType::kNone,
                       .addr_data = {},
                       .multicast = true};
  if (text.find('@') != std::string_view::npos) {
    const absl::StatusOr<wsc::Ipv4AddrData> addr =
        wsc::ParseIpv4AddrData(route_dest.second, e131::kPort);
    if (!addr.ok()) return addr.status();
    route.addr_type = wsc::AddrType::kIpv4;
    route.addr_data.assign(addr->begin(), addr->end());
    route.multicast = false;
  }
  return route;
}

SacnToWsc::SacnToWsc(std::vector<SacnInputRoute> routes, const Router& router,
                     FramePool& pool)
    : router_(router), pool_(pool) {
  for (SacnInputRoute& route : routes) {
    const uint16_t universe = route.input_universe;
    routes_[universe].push_back(
        {.config = std::move(route), .source = router.AddSource()});
  }
}

std::vector<uint16_t> SacnToWsc::universes() const {
  std::vector<uint16_t> out;
  for (const auto& [universe, routes] : routes_) out.push_back(universe);
  std::ranges::sort(out);
  return out;
}

void SacnToWsc::OnUniverse(uint16_t universe, uint8_t priority,
                           std::span<const uint8_t> slots) {
  const auto it = routes_.find(universe);
  if (it == routes_.end()) return;
  for (const Route& route : it->second) Forward(route, priority, slots);
}

void SacnToWsc::OnUniverseLost(uint16_t universe) {
  const auto it = routes_.find(universe);
  if (it == routes_.end()) return;
  for (const Route& route : it->second) router_.RemoveSource(route.source);
}

absl::Status SacnToWsc::Inject(const wsc::Packet& packet, SourceId source) {
  absl::StatusOr<std::shared_ptr<Frame>> frame = pool_.Acquire(kMaxPacketSize);
  if (!frame.ok()) return frame.status();
  const absl::StatusOr<size_t> size =
      wsc::Encode(packet, (*frame)->mutable_buffer());
  if (!size.ok()) return size.status();
  (*frame)->set_size(*size);
  std::shared_ptr<const Frame> filled = *std::move(frame);
  // The routed packet views the pooled frame, as a session's does.
  absl::StatusOr<wsc::Packet> decoded = wsc::Decode(filled->bytes());
  if (!decoded.ok()) return decoded.status();
  return router_.Route({.frame = std::move(filled),
                        .packet = *std::move(decoded),
                        .reply = {},
                        .source = source});
}

void SacnToWsc::Forward(const Route& route, uint8_t priority,
                        std::span<const uint8_t> slots) {
  const SacnInputRoute& config = route.config;
  const std::array<uint8_t, 1> priority_value = {priority};
  last_id_ = last_id_ == 0xFFFFFFFF ? 1 : last_id_ + 1;
  const wsc::Packet packet{
      .header = {.flags = static_cast<uint16_t>(
                     wsc::flags::kTransport | wsc::flags::kGateway |
                     (config.multicast ? wsc::flags::kMulticast : 0)),
                 .id = last_id_},
      .transport =
          wsc::TransportDescriptor{
              .protocol = config.protocol,
              .iface = config.iface,
              .addr_type = config.addr_type,
              .addr_data = config.addr_data,
              .params = {{wsc::ParamKey::kPriority, priority_value}}},
      .body = wsc::StreamChannels{.universe = config.output_universe,
                                  .start_channel = 1,
                                  .values = slots}};

  if (absl::Status status = Inject(packet, route.source); !status.ok()) {
    LOG_EVERY_N_SEC(WARNING, 5)
        << "sACN input universe " << config.input_universe << ": " << status;
  }
}

}  // namespace wsc_server

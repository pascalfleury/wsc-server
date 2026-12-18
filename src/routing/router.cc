#include "src/routing/router.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/status_macros.h"
#include "libwsc/types.h"
#include "libwsc/validate.h"

namespace wsc_server {
namespace {

std::string Describe(wsc::Protocol protocol, wsc::Iface iface) {
  return absl::StrCat("protocol 0x", absl::Hex(static_cast<uint8_t>(protocol)),
                      " on iface 0x", absl::Hex(static_cast<uint8_t>(iface)));
}

}  // namespace

absl::Status Router::Register(OutputAdapter& adapter) {
  for (const wsc::Protocol protocol : adapter.protocols()) {
    for (const wsc::Iface iface : adapter.ifaces()) {
      if (adapters_.contains({protocol, iface})) {
        return absl::AlreadyExistsError(
            absl::StrCat(Describe(protocol, iface), " has an adapter"));
      }
    }
  }
  for (const wsc::Protocol protocol : adapter.protocols()) {
    for (const wsc::Iface iface : adapter.ifaces()) {
      adapters_.emplace(Key{protocol, iface}, &adapter);
    }
  }
  all_.push_back(&adapter);
  return absl::OkStatus();
}

void Router::SetNextHop(OutputAdapter& next,
                        std::vector<Ipv4Network> networks) {
  next_hop_ = &next;
  networks_ = std::move(networks);
  all_.push_back(&next);
}

bool Router::SeesTarget(uint16_t flags,
                        const wsc::TransportDescriptor& td) const {
  if ((flags & wsc::flags::kMulticast) != 0 ||
      td.addr_type != wsc::AddrType::kIpv4 || td.addr_data.size() < 4) {
    return true;
  }
  const std::span<const uint8_t> to = td.addr_data.first(4);
  const bool broadcast = absl::c_all_of(to, [](uint8_t b) { return b == 255; });
  const bool multicast = to[0] >= 224 && to[0] <= 239;
  if (to[0] == 127 || broadcast || multicast) return true;
  return absl::c_any_of(networks_, [to](const Ipv4Network& net) {
    for (size_t i = 0; i < 4; ++i) {
      if ((to[i] & net.netmask[i]) != (net.address[i] & net.netmask[i])) {
        return false;
      }
    }
    return true;
  });
}

SourceId Router::AddSource() const {
  return static_cast<SourceId>(
      last_source_.fetch_add(1, std::memory_order_relaxed) + 1);
}

void Router::RemoveSource(SourceId source) const {
  for (OutputAdapter* adapter : all_) adapter->RemoveSource(source);
}

absl::Status Router::Route(Message message) const {
  const wsc::Packet& packet = message.packet;
  RETURN_IF_ERROR(wsc::Validate(packet));
  // GW = 1 implies a Transport Descriptor (flag invariants, checked by Decode).
  if ((packet.header.flags & wsc::flags::kGateway) == 0 ||
      !packet.transport.has_value()) {
    return wsc::Error(wsc::ErrorCode::kNoRoute,
                      "packet does not request gateway forwarding (GW = 0)");
  }
  const wsc::TransportDescriptor& td = *packet.transport;
  const auto it = adapters_.find(Key{td.protocol, td.iface});
  if (next_hop_ != nullptr &&
      (it == adapters_.end() || !it->second->enabled() ||
       !SeesTarget(packet.header.flags, td) || !it->second->Reaches(packet))) {
    next_hop_->Submit(std::move(message));
    return absl::OkStatus();
  }
  if (it == adapters_.end()) {
    return wsc::Error(wsc::ErrorCode::kNoRoute,
                      absl::StrCat("no output adapter for ",
                                   Describe(td.protocol, td.iface)));
  }
  OutputAdapter& adapter = *it->second;
  if (!adapter.enabled()) {
    return wsc::Error(
        wsc::ErrorCode::kConfigError,
        absl::StrCat("output adapter for ", Describe(td.protocol, td.iface),
                     " is disabled"));
  }
  if (std::holds_alternative<wsc::StateQuery>(packet.body) &&
      !adapter.TakesQueries()) {
    Answer(message, {.status = wsc::AnswerStatus::kNotSupported,
                     .format = wsc::AnswerFormat::kRaw,
                     .data = {}});
    return absl::OkStatus();
  }
  adapter.Submit(std::move(message));
  return absl::OkStatus();
}

}  // namespace wsc_server

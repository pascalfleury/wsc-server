#include "src/outputs/rdm/artnet_rdm.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <utility>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"

namespace wsc_server {

ArtNetRdm::ArtNetRdm(RdmAdapter& adapter, DatagramSender& sender,
                     std::set<uint16_t> excluded, Live<size_t> max_devices,
                     Metrics& metrics)
    : adapter_(adapter),
      devices_(std::move(excluded), sender, max_devices),
      transactions_(
          adapter.uid(),
          [&sender](const RdmPort& port,
                    std::span<const uint8_t> message) -> absl::Status {
            const auto& gateway = std::get<GatewayPort>(port);
            std::array<uint8_t, artnet::kMaxRdmPacketSize> packet{};
            const absl::StatusOr<size_t> size = artnet::EncodeRdm(
                {.port_address = gateway.port_address, .message = message},
                packet);
            if (!size.ok()) return size.status();
            return sender.Send({.address = gateway.ip, .port = artnet::kPort},
                               std::span(packet).first(*size));
          },
          metrics,
          {.devices = [this] { return devices_.List(std::nullopt); },
           .on_queued = [&adapter](
                            const RdmPort& /*port*/,
                            const rdm::Response& r) { adapter.OnQueued(r); }}) {
  adapter.Add(*this);
}

void ArtNetRdm::OnNode(const artnet::Node& node) {
  if (node.rdm_port_addresses.empty()) return;
  adapter_.Post([this, node](absl::Time now) { devices_.OnNode(node, now); });
}

void ArtNetRdm::OnTodData(const std::array<uint8_t, 4>& from,
                          artnet::TodData tod) {
  adapter_.Post([this, from, tod = std::move(tod)](absl::Time now) {
    devices_.OnTodData(from, tod, now);
  });
}

void ArtNetRdm::OnRdm(const std::array<uint8_t, 4>& from,
                      const artnet::RdmPacket& packet) {
  adapter_.Post(
      [this,
       port = GatewayPort{.ip = from, .port_address = packet.port_address},
       message =
           std::vector<uint8_t>(packet.message.begin(), packet.message.end())](
          absl::Time now) { transactions_.OnRdm(port, message, now); });
}

void ArtNetRdm::Request(const RdmPort& port, RdmQuery query, SourceId source,
                        absl::Time /*now*/, Done done) {
  transactions_.Add(port, std::move(query), source, std::move(done));
}

absl::Time ArtNetRdm::Tick(absl::Time now) {
  const absl::Time next = devices_.Tick(now);
  return std::min(next, transactions_.Tick(now));
}

}  // namespace wsc_server

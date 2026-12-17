#include "src/outputs/rdm/rdm_adapter.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "libwsc_server/packet_handler.h"
#include "src/outputs/rdm/rdm_query.h"

namespace wsc_server {

rdm::Uid ServerRdmUid(const Uuid& server_id) {
  constexpr uint16_t kEstaPrototype = 0x7FF0;
  const std::array<uint8_t, 16> hash =
      Uuid::FromName(server_id, "rdm-uid").bytes();
  // The top bit stays clear, so it never looks like a broadcast.
  return {.manufacturer = kEstaPrototype,
          .device = (uint32_t{hash[0]} << 24 | uint32_t{hash[1]} << 16 |
                     uint32_t{hash[2]} << 8 | uint32_t{hash[3]}) &
                    0x7FFFFFFF};
}

RdmAdapter::RdmAdapter(const asio::any_io_executor& executor,
                       const Clock& clock, RdmConfig config,
                       DatagramSender& sender, Metrics& metrics)
    : strand_(asio::make_strand(executor)),
      timer_(strand_, [this] { Tick(); }),
      clock_(clock),
      config_(std::move(config)),
      devices_(config_.excluded, sender),
      transactions_(config_.server, sender, metrics),
      applied_(metrics.At({"outputs", "rdm", "applied"})),
      rejected_(metrics.At({"outputs", "rdm", "rejected"})) {}

void RdmAdapter::Submit(Message message) {
  asio::post(strand_, [this, message = std::move(message)] {
    Handle(message);
    Tick();
  });
}

void RdmAdapter::RemoveSource(SourceId source) {
  asio::post(strand_, [this, source] {
    transactions_.Remove(source);
    Tick();
  });
}

void RdmAdapter::OnNode(const artnet::Node& node) {
  if (!config_.enabled || node.rdm_port_addresses.empty()) return;
  asio::post(strand_, [this, node] {
    devices_.OnNode(node, clock_.Now());
    Tick();
  });
}

void RdmAdapter::OnTodData(const std::array<uint8_t, 4>& from,
                           artnet::TodData tod) {
  if (!config_.enabled) return;
  asio::post(strand_, [this, from, tod = std::move(tod)] {
    devices_.OnTodData(from, tod, clock_.Now());
    Tick();
  });
}

void RdmAdapter::OnRdm(const std::array<uint8_t, 4>& from,
                       const artnet::RdmPacket& packet) {
  if (!config_.enabled) return;
  asio::post(
      strand_,
      [this, port = RdmPort{.ip = from, .port_address = packet.port_address},
       message =
           std::vector<uint8_t>(packet.message.begin(), packet.message.end())] {
        transactions_.OnRdm(port, message, clock_.Now());
        Tick();
      });
}

void RdmAdapter::WithDevices(
    absl::AnyInvocable<void(std::vector<RdmDevice>)> use) {
  asio::post(strand_, [this, use = std::move(use)]() mutable {
    use(devices_.List(std::nullopt));
  });
}

void RdmAdapter::Handle(const Message& message) {
  absl::StatusOr<RdmQuery> query = ParseRdmQuery(message.packet);
  if (!query.ok()) {
    rejected_.Add();
    Report(message, query.status());
    return;
  }
  applied_.Add();
  // A transaction may take a while: keep no Frame for it.
  const auto answer = [reply = message.reply,
                       header = message.packet.header](QueryAnswer a) {
    if (const std::shared_ptr<ReplySink> sink = reply.lock()) {
      sink->OnAnswer(header, std::move(a));
    }
  };
  if (query->kind == RdmQuery::Kind::kDiscover) {
    answer(FormatAnswer(*query, devices_.List(query->gateway)));
    return;
  }
  const std::optional<RdmPort> port = devices_.Find(query->uid, query->gateway);
  if (!port) {
    answer(FormatAnswer(*query, RdmResult{}));
    return;
  }
  transactions_.Add(*port, *query, message.source,
                    [answer, query = *query](RdmResult result) {
                      answer(FormatAnswer(query, std::move(result)));
                    });
}

void RdmAdapter::Tick() {
  const absl::Time now = clock_.Now();
  const absl::Time next = std::min(devices_.Tick(now), transactions_.Tick(now));
  ReportChanges();
  timer_.ArmFor(next, now);
}

void RdmAdapter::ReportChanges() {
  if (!config_.on_change) return;
  std::map<rdm::Uid, RdmPort> current;
  for (const RdmDevice& device : devices_.List(std::nullopt)) {
    current.try_emplace(device.uid, device.port);
    const auto known = known_.find(device.uid);
    if (known == known_.end() || known->second != current[device.uid]) {
      known_[device.uid] = current[device.uid];
      config_.on_change(device, true);
    }
  }
  std::erase_if(known_, [&](const auto& entry) {
    if (current.contains(entry.first)) return false;
    config_.on_change(
        {.uid = entry.first, .port = entry.second, .last_seen = {}}, false);
    return true;
  });
}

}  // namespace wsc_server

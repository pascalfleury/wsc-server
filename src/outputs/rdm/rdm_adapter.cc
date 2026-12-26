#include "src/outputs/rdm/rdm_adapter.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "libwsc/error.h"
#include "libwsc/types.h"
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
                       const Clock& clock, RdmConfig config, Metrics& metrics)
    : strand_(asio::make_strand(executor)),
      timer_(strand_, [this] { Tick(); }),
      clock_(clock),
      config_(std::move(config)),
      applied_(metrics.At({"outputs", "rdm", "applied"})),
      rejected_(metrics.At({"outputs", "rdm", "rejected"})) {}

void RdmAdapter::Post(absl::AnyInvocable<void(absl::Time now)> work) {
  asio::post(strand_, [this, work = std::move(work)]() mutable {
    work(clock_.Now());
    Tick();
  });
}

void RdmAdapter::OnParameter(const rdmnet::Answer& answer) {
  if (config_.on_parameter) config_.on_parameter(answer);
}

void RdmAdapter::OnQueued(const rdm::Response& response) {
  OnParameter({.uid = response.source,
               .sub_device = response.sub_device,
               .pid = response.pid,
               .data = {response.data.begin(), response.data.end()}});
}

void RdmAdapter::Submit(Message message) {
  Post([this, message = std::move(message)](absl::Time /*now*/) {
    Handle(message);
  });
}

void RdmAdapter::RemoveSource(SourceId source) {
  Post([this, source](absl::Time /*now*/) {
    for (RdmTransport* transport : transports_) transport->Remove(source);
  });
}

void RdmAdapter::WithDevices(
    absl::AnyInvocable<void(std::vector<RdmDevice>)> use) {
  asio::post(strand_, [this, use = std::move(use)]() mutable {
    std::vector<RdmDevice> list;
    for (const RdmTransport* transport : transports_) {
      const std::vector<RdmDevice> more = transport->Devices(RdmQuery{});
      list.insert(list.end(), more.begin(), more.end());
    }
    use(std::move(list));
  });
}

void RdmAdapter::Handle(const Message& message) {
  absl::StatusOr<RdmQuery> query = ParseRdmQuery(message.packet);
  if (!query.ok()) {
    rejected_.Add();
    Report(message, query.status());
    return;
  }
  const auto found =
      std::ranges::find(transports_, query->transport, &RdmTransport::kind);
  const absl::Status status =
      found != transports_.end()
          ? (*found)->Check(*query)
          : wsc::Error(wsc::ErrorCode::kConfigError,
                       "this way to RDM devices did not start; the server's "
                       "log says why");
  if (!status.ok()) {
    rejected_.Add();
    Report(message, status);
    return;
  }
  if ((message.packet.header.flags & wsc::flags::kMulticast) != 0) {  // F-17
    LOG_EVERY_N_SEC(WARNING, 5)
        << "RDM has no multicast, the MC flag is ignored";
  }
  RdmTransport& transport = **found;
  applied_.Add();
  // A transaction may take a while: keep no Frame for it.
  const auto answer = [reply = message.reply,
                       header = message.packet.header](QueryAnswer a) {
    if (const std::shared_ptr<ReplySink> sink = reply.lock()) {
      sink->OnAnswer(header, std::move(a));
    }
  };
  if (query->kind == RdmQuery::Kind::kDiscover) {
    answer(FormatAnswer(*query, transport.Devices(*query)));
    return;
  }
  const std::vector<RdmDevice> devices = transport.Devices(*query);
  const auto device = std::ranges::find(devices, query->uid, &RdmDevice::uid);
  if (device == devices.end()) {
    answer(FormatAnswer(*query, RdmResult{}));
    return;
  }
  transport.Request(device->port, *query, message.source, clock_.Now(),
                    [answer, query = *query](RdmResult result) {
                      answer(FormatAnswer(query, std::move(result)));
                    });
}

void RdmAdapter::Tick() {
  const absl::Time now = clock_.Now();
  absl::Time next = absl::InfiniteFuture();
  for (RdmTransport* transport : transports_) {
    next = std::min(next, transport->Tick(now));
  }
  ReportChanges();
  timer_.ArmFor(next, now);
}

void RdmAdapter::ReportChanges() {
  if (!config_.on_change) return;
  uint64_t changes = 0;
  for (const RdmTransport* transport : transports_) {
    changes += transport->changes();
  }
  if (changes == reported_) return;
  reported_ = changes;
  std::map<rdm::Uid, RdmPort> current;
  for (const RdmTransport* transport : transports_) {
    for (const RdmDevice& device : transport->Devices(RdmQuery{})) {
      if (!current.try_emplace(device.uid, device.port).second) continue;
      const auto known = known_.find(device.uid);
      if (known != known_.end() && known->second == device.port) continue;
      known_.insert_or_assign(device.uid, device.port);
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

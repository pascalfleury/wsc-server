#include "src/outputs/rdm/rdmnet_rdm.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <set>
#include <utility>
#include <variant>

#include "absl/status/status.h"
#include "absl/time/time.h"
#include "libwsc/error.h"

namespace wsc_server {

RdmnetRdm::RdmnetRdm(RdmAdapter& adapter, rdmnet::CommandSender& link,
                     Live<size_t> max_devices)
    : adapter_(adapter),
      link_(link),
      devices_(
          [this](rdmnet::Command command) {
            link_.Send(++last_command_, std::move(command));
          },
          max_devices) {
  adapter.Add(*this);
}

rdmnet::LinkEvents RdmnetRdm::Events() {
  return {
      .on_broker =
          [this](std::optional<rdmnet::BrokerAddress> broker) {
            adapter_.Post([this, broker](absl::Time now) {
              broker_ = broker;
              // The new one sends its devices.
              devices_.OnGateways({}, now);
              requests_.FailAll();
            });
          },
      .on_devices =
          [this](std::set<rdm::Uid> devices) {
            adapter_.Post([this, devices = std::move(devices)](absl::Time now) {
              devices_.OnGateways(devices, now);
            });
          },
      .on_answer =
          [this](rdmnet::Answer answer) {
            adapter_.Post([this, answer = std::move(answer)](absl::Time now) {
              const bool about_tables = devices_.OnAnswer(answer, now);
              const bool asked = requests_.OnAnswer(answer);
              if (!answer.sequence && !about_tables && !asked && !answer.nack) {
                adapter_.OnParameter(answer);
              }
            });
          },
      .on_no_answer =
          [this](uint32_t id) {
            adapter_.Post(
                [this, id](absl::Time /*now*/) { requests_.OnNoAnswer(id); });
          }};
}

absl::Status RdmnetRdm::Check(const RdmQuery& query) const {
  if (query.gateway && (!broker_ || broker_->ip != *query.gateway)) {
    return wsc::Error(wsc::ErrorCode::kNoRoute,
                      "the server is not connected to this RDMnet Broker");
  }
  return absl::OkStatus();
}

void RdmnetRdm::Request(const RdmPort& port, RdmQuery query, SourceId source,
                        absl::Time now, Done done) {
  if (!requests_.Add(++last_command_, source, now, std::move(done))) return;
  const auto& gateway = std::get<RdmnetPort>(port);
  link_.Send(last_command_, {.gateway = gateway.gateway,
                             .endpoint = gateway.endpoint,
                             .uid = query.uid,
                             .sub_device = query.sub_device,
                             .set = query.kind == RdmQuery::Kind::kSet,
                             .pid = query.pid,
                             .data = std::move(query.data)});
}

absl::Time RdmnetRdm::Tick(absl::Time now) {
  const absl::Time next = devices_.Tick(now);
  return std::min(next, requests_.Tick(now));
}

}  // namespace wsc_server

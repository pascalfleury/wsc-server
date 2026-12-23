#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_RDMNET_RDM_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_RDMNET_RDM_H_

#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <vector>

#include "absl/status/status.h"
#include "absl/time/time.h"
#include "libwsc_server/value.h"
#include "src/outputs/rdm/rdm_adapter.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/outputs/rdm/rdm_query.h"
#include "src/outputs/rdm/rdm_transport.h"
#include "src/outputs/rdm/rdmnet_devices.h"
#include "src/outputs/rdm/rdmnet_requests.h"
#include "src/rdm/rdm.h"
#include "src/rdmnet/controller.h"
#include "src/rdmnet/link.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// RDM through an RDMnet Broker.
class RdmnetRdm final : public RdmTransport {
 public:
  // Adds itself to `adapter`. Holds `max_devices`: anybody on the network can
  // list some.
  RdmnetRdm(RdmAdapter& adapter, rdmnet::CommandSender& link,
            Live<size_t> max_devices);

  // What the link to the Broker reports. Thread-safe.
  rdmnet::LinkEvents Events();

  // The Broker that the server is connected to; on the adapter's strand.
  [[nodiscard]] const std::optional<rdmnet::BrokerAddress>& broker() const {
    return broker_;
  }

  [[nodiscard]] RdmQuery::Transport kind() const override {
    return RdmQuery::Transport::kRdmnet;
  }
  [[nodiscard]] absl::Status Check(const RdmQuery& query) const override;
  [[nodiscard]] std::vector<RdmDevice> Devices(
      const RdmQuery& /*query*/) const override {
    return devices_.List();
  }
  [[nodiscard]] uint64_t changes() const override { return devices_.changes(); }
  void Request(const RdmPort& port, RdmQuery query, SourceId source,
               absl::Time now, Done done) override;
  void Remove(SourceId source) override { requests_.Remove(source); }
  absl::Time Tick(absl::Time now) override;

 private:
  RdmAdapter& adapter_;
  rdmnet::CommandSender& link_;
  uint32_t last_command_ = 0;
  std::optional<rdmnet::BrokerAddress> broker_;
  RdmnetDevices devices_;
  RdmnetRequests requests_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_RDMNET_RDM_H_

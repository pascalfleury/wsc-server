#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_RDM_TRANSPORT_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_RDM_TRANSPORT_H_

#include <cstdint>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/time/time.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/outputs/rdm/rdm_query.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// A way to RDM devices: Art-Net gateways, USB DMX widgets, an RDMnet Broker.
// Knows the devices there and carries GETs and SETs to them. RdmAdapter calls
// it on its strand; what comes from outside gets there through
// RdmAdapter::Post().
class RdmTransport {
 public:
  using Done = absl::AnyInvocable<void(RdmResult)>;

  virtual ~RdmTransport() = default;

  [[nodiscard]] virtual RdmQuery::Transport kind() const = 0;
  // Why the query cannot be answered at all.
  [[nodiscard]] virtual absl::Status Check(const RdmQuery& /*query*/) const {
    return absl::OkStatus();
  }
  // The devices that the query's address reaches, by UID; all without one.
  [[nodiscard]] virtual std::vector<RdmDevice> Devices(
      const RdmQuery& query) const = 0;
  // Grows whenever Devices() may list others, or elsewhere, than before.
  [[nodiscard]] virtual uint64_t changes() const = 0;

  // Carries a GET or SET to the device on `port`, one of Devices(). `done`
  // gets the result, once, unless the source goes.
  virtual void Request(const RdmPort& port, RdmQuery query, SourceId source,
                       absl::Time now, Done done) = 0;
  // Drops the source's requests without a result (F-45).
  virtual void Remove(SourceId source) = 0;
  // Does what is due; returns the next deadline.
  virtual absl::Time Tick(absl::Time now) = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_RDM_TRANSPORT_H_

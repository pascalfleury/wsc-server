#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_RDMNET_DEVICES_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_RDMNET_DEVICES_H_

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <utility>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/time/time.h"
#include "libwsc_server/value.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/rdm/rdm.h"
#include "src/rdmnet/controller.h"

namespace wsc_server {

// The RDM devices at an RDMnet Broker: the RDMnet devices themselves, and
// those behind the ports (endpoints) of gateways, which it asks the gateways
// for (E1.37-7). Pure logic: the caller supplies the time and runs Tick().
// Not thread-safe: lives on a strand.
class RdmnetDevices {
 public:
  using Sender = absl::AnyInvocable<void(rdmnet::Command)>;

  // Gateways report changes; this is for those that do not.
  static constexpr absl::Duration kAskInterval = absl::Seconds(60);
  // After a question without an answer.
  static constexpr absl::Duration kAskAgain = absl::Seconds(10);
  // Anybody on the network can join the Broker: what one may hold.
  static constexpr size_t kMaxGateways = 1024;
  static constexpr size_t kMaxEndpoints = 1024;  // of one gateway
  static constexpr size_t kMaxDevices = 512;     // behind one endpoint

  // Holds `max_devices` behind all gateways together.
  RdmnetDevices(Sender send, Live<size_t> max_devices)
      : send_(std::move(send)), max_devices_(max_devices) {}

  // All the RDMnet devices at the Broker now; none without a Broker.
  void OnGateways(const std::set<rdm::Uid>& gateways, absl::Time now);
  // Every answer and change report. Returns whether it was about the tables.
  bool OnAnswer(const rdmnet::Answer& answer, absl::Time now);

  // Asks what is due; returns the next deadline.
  absl::Time Tick(absl::Time now);

  // The devices by UID.
  [[nodiscard]] std::vector<RdmDevice> List() const;
  // Grows whenever List() may give other devices or ports.
  [[nodiscard]] uint64_t changes() const { return changes_; }

 private:
  struct Table {
    std::vector<rdm::Uid> uids;
    absl::Time last_seen;
    absl::Time next_ask = absl::InfinitePast();
  };
  struct Gateway {
    absl::Time last_seen;
    absl::Time next_ask = absl::InfinitePast();  // for its endpoints
    std::map<uint16_t, Table> endpoints;
  };

  Sender send_;
  const Live<size_t> max_devices_;
  std::map<rdm::Uid, Gateway> gateways_;
  uint64_t changes_ = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_RDMNET_DEVICES_H_

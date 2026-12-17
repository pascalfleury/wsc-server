#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_RDMNET_REQUESTS_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_RDMNET_REQUESTS_H_

#include <cstddef>
#include <cstdint>
#include <map>

#include "absl/functional/any_invocable.h"
#include "absl/time/time.h"
#include "src/outputs/rdm/rdm_query.h"
#include "src/rdmnet/controller.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// The GETs and SETs on their way through an RDMnet Broker. RDMnet runs over
// TCP, and gateways repeat and poll on their lines by themselves, so all there
// is to do is to wait for the one answer. Pure logic, as RdmTransactions.
class RdmnetRequests {
 public:
  using Done = absl::AnyInvocable<void(RdmResult)>;

  static constexpr absl::Duration kGiveUp = absl::Seconds(30);
  static constexpr size_t kMaxWaiting = 1024;

  // Waits for the answer to command `id`; `done` gets it, once, unless the
  // source goes. Returns false when too many wait: `done` is told so, and the
  // command should not be sent.
  bool Add(uint32_t id, SourceId source, absl::Time now, Done done);
  // Drops the source's requests without a result (F-45).
  void Remove(SourceId source);

  // Returns whether a request waited for it.
  bool OnAnswer(const rdmnet::Answer& answer);
  void OnNoAnswer(uint32_t id);
  // The Broker is gone, and the answers with it.
  void FailAll();

  // Ends what timed out; returns the next deadline.
  absl::Time Tick(absl::Time now);

 private:
  struct Request {
    SourceId source;
    absl::Time give_up;
    Done done;
  };

  std::map<uint32_t, Request> waiting_;  // by id, so in order of time
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_RDMNET_REQUESTS_H_

#ifndef WSC_SERVER_SRC_ROUTING_ROUTER_H_
#define WSC_SERVER_SRC_ROUTING_ROUTER_H_

#include <atomic>
#include <cstdint>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "libwsc/types.h"
#include "src/routing/message.h"
#include "src/routing/output_adapter.h"
#include "src/routing/peers.h"

namespace wsc_server {

// Stateless forward routing (DATAPATH.org): a packet's Transport Descriptor
// alone decides the output adapter, by (protocol, iface). Adapters are
// registered at startup; Route() may then be called from any thread.
class Router {
 public:
  // Registers the adapter for each of its protocols and interfaces. Fails
  // with AlreadyExists, registering nothing, when a (protocol, iface) has an
  // adapter already.
  absl::Status Register(OutputAdapter& adapter);
  // Passes on to `next` what no adapter here takes, and what the adapter
  // does not place here (OutputAdapter::Place(), DECISIONS.org D-46). Call
  // before routing.
  void SetNextHop(OutputAdapter& next);
  // Passes on to `peers` what they are chosen for (Peers::Choose(), D-46),
  // before the next hop. Call before routing.
  void SetPeers(const Peers& peers);

  // Validates the packet and submits it to the adapter of its protocol.
  // Failures carry the WSC error code for the STATE_ERROR reply (error.h):
  // the Validate() codes, NO_ROUTE when GW = 0 or no adapter handles the
  // (protocol, iface), CONFIG_ERROR when that adapter is off; unless the
  // peers or the next hop take it. A query for an adapter that takes none
  // is answered here. A packet that goes to several gets one reply (FanIn).
  absl::Status Route(Message message) const;

  // A new source id, unique for the router's lifetime. Thread-safe.
  SourceId AddSource() const;
  // Tells every adapter that the source is gone (F-28). Thread-safe.
  void RemoveSource(SourceId source) const;

 private:
  using Key = std::pair<wsc::Protocol, wsc::Iface>;

  // Outputs the message here, by `adapter` (null: none) placed so.
  // `key`: the message's protocol and interface.
  absl::Status Here(OutputAdapter* adapter, Placement placement, Key key,
                    Message message) const;

  absl::flat_hash_map<Key, OutputAdapter*> adapters_;
  std::vector<OutputAdapter*> all_;  // each adapter once, the next hop too
  OutputAdapter* next_hop_ = nullptr;
  const Peers* peers_ = nullptr;
  mutable std::atomic<uint64_t> last_source_ = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_ROUTING_ROUTER_H_

#ifndef WSC_SERVER_SRC_ROUTING_ROUTER_H_
#define WSC_SERVER_SRC_ROUTING_ROUTER_H_

#include <array>
#include <atomic>
#include <cstdint>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "src/routing/message.h"
#include "src/routing/output_adapter.h"

namespace wsc_server {

// An IPv4 network of one of this computer's interfaces.
struct Ipv4Network {
  std::array<uint8_t, 4> address{};
  std::array<uint8_t, 4> netmask{};
};

// Stateless forward routing (DATAPATH.org): a packet's Transport Descriptor
// alone decides the output adapter, by (protocol, iface). Adapters are
// registered at startup; Route() may then be called from any thread.
class Router {
 public:
  // Registers the adapter for each of its protocols and interfaces. Fails
  // with AlreadyExists, registering nothing, when a (protocol, iface) has an
  // adapter already.
  absl::Status Register(OutputAdapter& adapter);
  // Passes what this server cannot do on to `next` (DECISIONS.org D-46): a
  // protocol without an output here or with its output off, a device that
  // its output does not reach, and an IPv4 target outside `networks`,
  // loopback, multicast and broadcast. Call before routing.
  void SetNextHop(OutputAdapter& next, std::vector<Ipv4Network> networks);

  // Validates the packet and submits it to the adapter of its protocol.
  // Failures carry the WSC error code for the STATE_ERROR reply (error.h):
  // the Validate() codes, NO_ROUTE when GW = 0 or no adapter handles the
  // (protocol, iface), CONFIG_ERROR when that adapter is disabled; unless
  // the next hop takes it. A query
  // for an adapter that takes none is answered here.
  absl::Status Route(Message message) const;

  // A new source id, unique for the router's lifetime. Thread-safe.
  SourceId AddSource() const;
  // Tells every adapter that the source is gone (F-28). Thread-safe.
  void RemoveSource(SourceId source) const;

 private:
  using Key = std::pair<wsc::Protocol, wsc::Iface>;

  // Whether the packet's IPv4 target, if it has one, is on this server's
  // networks.
  [[nodiscard]] bool SeesTarget(uint16_t flags,
                                const wsc::TransportDescriptor& td) const;

  absl::flat_hash_map<Key, OutputAdapter*> adapters_;
  std::vector<OutputAdapter*> all_;  // each adapter once, the next hop too
  OutputAdapter* next_hop_ = nullptr;
  std::vector<Ipv4Network> networks_;
  mutable std::atomic<uint64_t> last_source_ = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_ROUTING_ROUTER_H_

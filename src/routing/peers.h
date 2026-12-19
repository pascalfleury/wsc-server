#ifndef WSC_SERVER_SRC_ROUTING_PEERS_H_
#define WSC_SERVER_SRC_ROUTING_PEERS_H_

#include "absl/container/inlined_vector.h"
#include "libwsc/packet.h"
#include "src/routing/output_adapter.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// The other servers on the network, as the Router sees them (DECISIONS.org
// D-46): an adapter per server that a packet is passed on to.
class Peers {
 public:
  using Chosen = absl::InlinedVector<OutputAdapter*, 2>;

  virtual ~Peers() = default;
  // The servers that also get `packet`, each once; `here` whether this
  // server outputs it. Called on any thread, for every packet.
  [[nodiscard]] virtual Chosen Choose(const wsc::Packet& packet,
                                      bool here) const = 0;
  // The source is gone (OutputAdapter::RemoveSource). Called on any thread.
  virtual void RemoveSource(SourceId source) const = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_ROUTING_PEERS_H_

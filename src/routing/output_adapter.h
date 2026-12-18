#ifndef WSC_SERVER_SRC_ROUTING_OUTPUT_ADAPTER_H_
#define WSC_SERVER_SRC_ROUTING_OUTPUT_ADAPTER_H_

#include <cstdint>
#include <span>

#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/routing/message.h"
#include "src/shaping/policy.h"

namespace wsc_server {

// Where a packet is best output (DECISIONS.org D-46).
enum class Placement : uint8_t {
  kHere,  // by this adapter
  // The adapter is switched off: the next hop takes the packet; without one,
  // the router answers CONFIG_ERROR.
  kOff,
  // The adapter could, but a next hop is better placed: the packet names a
  // device that this server does not have, or a unicast target outside its
  // networks. Without a next hop, the adapter takes it.
  kBetterElsewhere,
};

// Forward sink for one downstream protocol, or for those that share its
// devices (MIDI, MSC, MTC), over one or more interfaces (ADAPTERS.org). It
// derives the stream from each message and owns that stream's arbiter and
// shaper.
class OutputAdapter {
 public:
  virtual ~OutputAdapter() = default;

  [[nodiscard]] virtual std::span<const wsc::Protocol> protocols() const = 0;
  // The interfaces this adapter serves for each of its protocols.
  [[nodiscard]] virtual std::span<const wsc::Iface> ifaces() const = 0;
  [[nodiscard]] virtual DeliveryModel model() const = 0;
  // Where `packet`, for one of its protocols, is best output. Called on any
  // thread, for every packet.
  [[nodiscard]] virtual Placement Place(const wsc::Packet& packet) const = 0;

  // Whether Submit() takes STATE_QUERY; otherwise the router answers them
  // with NOT_SUPPORTED.
  [[nodiscard]] virtual bool TakesQueries() const { return false; }

  // Takes a validated message for one of its protocols. Called on any thread;
  // the adapter posts it to its own strand, and reports the result exactly once
  // with Report() or Answer() (message.h).
  virtual void Submit(Message message) = 0;

  // The source is gone (session closed or timed out, sACN source lost): it
  // leaves every merge at once, and streams left without a source apply
  // their loss action (F-28). Called on any thread.
  virtual void RemoveSource(SourceId source) = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_ROUTING_OUTPUT_ADAPTER_H_

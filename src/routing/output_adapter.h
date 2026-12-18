#ifndef WSC_SERVER_SRC_ROUTING_OUTPUT_ADAPTER_H_
#define WSC_SERVER_SRC_ROUTING_OUTPUT_ADAPTER_H_

#include <span>

#include "libwsc/types.h"
#include "src/routing/message.h"
#include "src/shaping/policy.h"

namespace wsc_server {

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
  // False when disabled by config; the router answers CONFIG_ERROR.
  [[nodiscard]] virtual bool enabled() const = 0;

  // Whether Submit() takes STATE_QUERY; otherwise the router answers them
  // with NOT_SUPPORTED.
  [[nodiscard]] virtual bool TakesQueries() const { return false; }

  // Whether this server has the device that the packet names, a USB port or
  // a MIDI port (D-46); network targets are the Router's. Called on any
  // thread, and only when there is a next hop.
  [[nodiscard]] virtual bool Reaches(const wsc::Packet& /*packet*/) const {
    return true;
  }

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

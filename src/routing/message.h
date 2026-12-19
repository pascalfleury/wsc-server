#ifndef WSC_SERVER_SRC_ROUTING_MESSAGE_H_
#define WSC_SERVER_SRC_ROUTING_MESSAGE_H_

#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "libwsc/packet.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/packet_handler.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// A decoded packet with the Frame its views point into, its source, and the
// sink for its result. Copies share the Frame (zero-copy fan-out, N-02).
struct Message {
  std::shared_ptr<const Frame> frame;
  wsc::Packet packet;
  std::weak_ptr<ReplySink> reply;  // empty or expired: nobody is listening
  SourceId source = SourceId::kNone;
  // The servers the packet passed through before this one (D-46); null or
  // empty when it comes from a client or an input of this server.
  std::shared_ptr<const std::vector<std::string>> via = nullptr;
  // From a peer (D-46): output here, never passed on to another server.
  bool from_peer = false;
  // Owns `reply` when the router made it: the sink that joins the replies of
  // a packet sent to several servers. Who keeps the message keeps it too.
  std::shared_ptr<ReplySink> keep_reply = nullptr;
};

// Reports the adapter's result for `message`. Adapters call it, or Answer(),
// exactly once per Submit().
inline void Report(const Message& message, const absl::Status& status) {
  if (const std::shared_ptr<ReplySink> sink = message.reply.lock()) {
    sink->OnResult(message.packet.header, status);
  }
}

// Answers the query in `message`.
inline void Answer(const Message& message, QueryAnswer answer) {
  if (const std::shared_ptr<ReplySink> sink = message.reply.lock()) {
    sink->OnAnswer(message.packet.header, std::move(answer));
  }
}

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_ROUTING_MESSAGE_H_

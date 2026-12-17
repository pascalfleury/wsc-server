#ifndef WSC_SERVER_LIBWSC_SERVER_PACKET_HANDLER_H_
#define WSC_SERVER_LIBWSC_SERVER_PACKET_HANDLER_H_

#include <memory>
#include <string>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "libwsc/packet.h"
#include "libwsc_server/frame.h"

namespace wsc_server {

// The hooks between the WSC sessions and the application behind them (the
// gateway's routing). The sessions speak the protocol; the application
// decides what a packet does.

// Where the application reports what it did with a packet (F-15, F-16): the
// session that received it. Thread-safe; the session moves the result to its
// own strand.
class ReplySink {
 public:
  virtual ~ReplySink() = default;
  // OK when the packet was accepted; otherwise a status carrying the WSC
  // error code (libwsc/error.h).
  virtual void OnResult(const wsc::Header& header,
                        const absl::Status& status) = 0;
};

// A decoded packet with the Frame its views point into, and the sink for its
// result.
struct ReceivedPacket {
  std::shared_ptr<const Frame> frame;
  wsc::Packet packet;
  std::weak_ptr<ReplySink> reply;  // expired: the session is gone
};

// Takes the unsolicited feedback (F-41) for one session. Thread-safe.
class FeedbackSink {
 public:
  virtual ~FeedbackSink() = default;
  // Whether the peer keeps up. When it does not, hold values back and ask
  // again later; what is sent anyway may be dropped.
  [[nodiscard]] virtual bool ReadyForFeedback() const = 0;
  // Sends the JSON text as STATE_ANSWER(query_id = 0).
  virtual void SendFeedback(std::shared_ptr<const std::string> json) = 0;
};

// The application side of one session: created when the session starts,
// destroyed when it ends. Called on the session's strand.
class PacketHandler {
 public:
  virtual ~PacketHandler() = default;
  // The session can send now. Called once, before any OnPacket(), or never.
  virtual void OnStart(const std::weak_ptr<FeedbackSink>& /*session*/) {}
  // A packet the session does not answer itself (all but STATE_QUERY,
  // STATE_ANSWER and STATE_ERROR). OK: accepted, and its result comes later
  // through `packet.reply`. Otherwise the status, with its WSC error code,
  // goes back at once as STATE_ERROR.
  virtual absl::Status OnPacket(ReceivedPacket packet) = 0;
};

// Makes the handler of each new session, given the client's address and port
// (empty when unknown). Called from the transports'
// threads, so it must be thread-safe.
using PacketHandlerFactory = absl::AnyInvocable<std::unique_ptr<PacketHandler>(
    const std::string& peer) const>;

}  // namespace wsc_server

#endif  // WSC_SERVER_LIBWSC_SERVER_PACKET_HANDLER_H_

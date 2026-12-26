#ifndef WSC_SERVER_LIBWSC_SERVER_PACKET_HANDLER_H_
#define WSC_SERVER_LIBWSC_SERVER_PACKET_HANDLER_H_

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc_server/frame.h"

namespace wsc_server {

// The hooks between the WSC sessions and the application behind them (the
// gateway's routing). The sessions speak the protocol; the application
// decides what a packet does.

// The answer to a STATE_QUERY.
struct QueryAnswer {
  wsc::AnswerStatus status = wsc::AnswerStatus::kSuccess;
  wsc::AnswerFormat format = wsc::AnswerFormat::kRaw;
  std::vector<uint8_t> data;
};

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
  // Answers the query with this header, instead of an OK result.
  virtual void OnAnswer(const wsc::Header& header, QueryAnswer answer) = 0;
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
  // A packet the session does not answer itself: all but STATE_ANSWER,
  // STATE_ERROR and, except for the queries that go to a device (GW = 1),
  // STATE_QUERY. OK: accepted, and its result or answer comes later through
  // `packet.reply`. Otherwise the status, with its WSC error code,
  // goes back at once as STATE_ERROR.
  virtual absl::Status OnPacket(ReceivedPacket packet) = 0;
  // System information for the answer to a keepalive (spec 04), as JSON text;
  // empty: none.
  [[nodiscard]] virtual std::string KeepaliveInfo() const { return {}; }
};

// Where a session comes from.
struct SessionOrigin {
  std::string peer;  // the client's address and port; empty when unknown
  // The servers the session's packets have passed through, from the URL's
  // via= (DECISIONS.org D-46); empty for a client.
  std::vector<std::string> via;
  // The URL's peer=1: from a peer, whose packets are output here and not
  // passed on.
  bool from_peer = false;
};

// Makes the handler of each new session. Called from the transports'
// threads, so it must be thread-safe.
using PacketHandlerFactory = absl::AnyInvocable<std::unique_ptr<PacketHandler>(
    const SessionOrigin& origin) const>;

}  // namespace wsc_server

#endif  // WSC_SERVER_LIBWSC_SERVER_PACKET_HANDLER_H_

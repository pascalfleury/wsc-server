#ifndef WSC_SERVER_LIBWSC_SERVER_SESSION_H_
#define WSC_SERVER_LIBWSC_SERVER_SESSION_H_

#include <array>
#include <cstdint>
#include <memory>
#include <span>

#include "absl/status/status.h"
#include "absl/time/time.h"
#include "libwsc/packet.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/packet_handler.h"

namespace wsc_server {

// The channel a Session talks over: one WSC packet per message (WebSocket
// binary message, WebRTC DataChannel message).
class SessionTransport {
 public:
  virtual ~SessionTransport() = default;
  virtual void Send(std::span<const uint8_t> packet) = 0;
  virtual void Close() = 0;
};

// One connected WSC peer (CODEC.org, Sessions; spec 06). Decodes each
// received Frame, answers keepalives itself and hands everything else to its
// PacketHandler; errors go back as STATE_ERROR with the offending packet's id
// (F-15), ACK requests are answered with STATE_ANSWER once the handler
// reported the packet accepted (F-16).
// Transport agnostic and not thread-safe: the transport calls it from one
// strand.
class Session {
 public:
  // A session silent for longer than this is closed (spec 06, F-12).
  static constexpr absl::Duration kTimeout = absl::Seconds(5);

  Session(SessionTransport& transport, std::unique_ptr<PacketHandler> handler,
          const Clock& clock);

  // Handles one received message already placed in a Frame (the transport
  // fills it on its own thread; FrameSource is thread-safe). Packets handed to
  // the handler carry `reply`, where it reports back (OnResult()).
  void OnFrame(std::shared_ptr<const Frame> frame,
               std::weak_ptr<ReplySink> reply);

  // The handler's result for a packet: STATE_ERROR with its id when it
  // failed, else STATE_ANSWER(SUCCESS) when it asked for ACK (F-15, F-16).
  void OnResult(const wsc::Header& header, const absl::Status& status);

  // Restarts the silence clock: the timeout counts from now. For transports
  // that connect after the session is created (WebRTC).
  void ResetTimeout() { last_received_ = clock_.Now(); }

  // Closes the transport when the peer has been silent for kTimeout; returns
  // true then. Call periodically.
  bool CloseIfTimedOut();

  // The transport is gone: the session ignores what still arrives, and its
  // handler is destroyed. Idempotent.
  void End();

 private:
  void Handle(ReceivedPacket received);
  void SendAnswer(uint32_t query_id, wsc::AnswerStatus status);
  // STATE_ERROR for a failed status that carries a WSC error code.
  void SendError(uint32_t offending_id, const absl::Status& status);
  void SendPacket(wsc::Header header, const wsc::Body& body);
  uint32_t NextId();

  SessionTransport& transport_;
  std::unique_ptr<PacketHandler> handler_;  // null once the session ended
  const Clock& clock_;
  absl::Time last_received_;
  uint32_t last_id_ = 0;
  std::array<uint8_t, 512> out_{};  // replies are small (no data payloads)
};

}  // namespace wsc_server

#endif  // WSC_SERVER_LIBWSC_SERVER_SESSION_H_

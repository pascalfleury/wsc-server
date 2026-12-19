#ifndef WSC_SERVER_LIBWSC_SERVER_SESSION_HOST_H_
#define WSC_SERVER_LIBWSC_SERVER_SESSION_HOST_H_

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>

#include "absl/status/status.h"
#include "libwsc/packet.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/frame.h"
#include "libwsc_server/packet_handler.h"
#include "libwsc_server/session.h"

namespace wsc_server {

// Runs one Session on its own strand, with a once-a-second timeout check.
// Owns the session's transport, and is the ReplySink of the messages it
// routes and the FeedbackSink of its handler. All but the constructor may be
// called from any thread.
class SessionHost final : public ReplySink,
                          public FeedbackSink,
                          public std::enable_shared_from_this<SessionHost> {
 public:
  SessionHost(std::unique_ptr<SessionTransport> transport,
              std::unique_ptr<PacketHandler> handler,
              const asio::any_io_executor& executor, const Clock& clock);

  // Starts the handler and the timeout checks; later calls do nothing.
  void Start();
  void Receive(std::shared_ptr<const Frame> frame);
  // A message with no Frame: answers it with `status` (Session::RefusedId()).
  void Refuse(std::span<const uint8_t> bytes, absl::Status status);
  void OnResult(const wsc::Header& header, const absl::Status& status) override;
  void OnAnswer(const wsc::Header& header, QueryAnswer answer) override;
  [[nodiscard]] bool ReadyForFeedback() const override;
  void SendFeedback(std::shared_ptr<const std::string> json) override;
  // Ends the session and stops the timer; the last posted work then releases
  // the host.
  void Stop();

  [[nodiscard]] SessionTransport& transport() { return *transport_; }

 private:
  void Arm();

  std::unique_ptr<SessionTransport> transport_;  // before session_: it uses it
  std::atomic<bool> started_ = false;
  // Bytes of feedback that wait for the strand.
  std::atomic<size_t> feedback_waiting_ = 0;
  bool stopped_ = false;  // on the strand; Stop() may come before Start()
  asio::strand<asio::any_io_executor> strand_;
  asio::steady_timer timer_;
  Session session_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_LIBWSC_SERVER_SESSION_HOST_H_

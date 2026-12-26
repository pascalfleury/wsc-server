#ifndef WSC_SERVER_SRC_FEEDBACK_FEEDBACK_SESSION_H_
#define WSC_SERVER_SRC_FEEDBACK_FEEDBACK_SESSION_H_

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "absl/status/status.h"
#include "libwsc_server/packet_handler.h"
#include "src/feedback/feedback_router.h"

namespace wsc_server {

// A session's handler that also connects the session to the FeedbackRouter
// while it lives; its packets go to `packets`.
class FeedbackSession final : public PacketHandler {
 public:
  FeedbackSession(std::unique_ptr<PacketHandler> packets,
                  FeedbackRouter& feedback, std::string peer)
      : packets_(std::move(packets)),
        feedback_(feedback),
        peer_(std::move(peer)) {}
  ~FeedbackSession() override {
    if (id_) feedback_.Disconnect(*id_);
  }
  FeedbackSession(const FeedbackSession&) = delete;
  FeedbackSession& operator=(const FeedbackSession&) = delete;

  void OnStart(const std::weak_ptr<FeedbackSink>& session) override {
    id_ = feedback_.Connect(session, peer_);
  }
  absl::Status OnPacket(ReceivedPacket packet) override {
    return packets_->OnPacket(std::move(packet));
  }
  [[nodiscard]] std::string KeepaliveInfo() const override {
    return packets_->KeepaliveInfo();
  }

 private:
  const std::unique_ptr<PacketHandler> packets_;
  FeedbackRouter& feedback_;
  const std::string peer_;
  std::optional<uint64_t> id_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_FEEDBACK_FEEDBACK_SESSION_H_

#ifndef WSC_SERVER_SRC_ROUTING_ROUTED_SESSION_H_
#define WSC_SERVER_SRC_ROUTING_ROUTED_SESSION_H_

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/status/status.h"
#include "libwsc/error.h"
#include "libwsc_server/packet_handler.h"
#include "src/routing/router.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// One WSC session as a source of the Router: routes its packets under its
// own source id, and takes the source out of the merges when the session
// ends (F-28). A session from another server (D-46) names the servers its
// packets passed through; one that names this server, `self`, or more than
// kMaxVia servers, is a loop, and its packets are refused. Packets from a
// peer are output here and not passed on (Message::from_peer).
class RoutedSession final : public PacketHandler {
 public:
  static constexpr size_t kMaxVia = 16;

  explicit RoutedSession(const Router& router, SessionOrigin origin = {},
                         std::string_view self = {})
      : router_(router),
        source_(router.AddSource()),
        loop_(origin.via.size() > kMaxVia ||
              (!self.empty() && absl::c_linear_search(origin.via, self))),
        from_peer_(origin.from_peer),
        via_(std::make_shared<const std::vector<std::string>>(
            std::move(origin.via))) {}
  ~RoutedSession() override { router_.RemoveSource(source_); }
  RoutedSession(const RoutedSession&) = delete;
  RoutedSession& operator=(const RoutedSession&) = delete;

  absl::Status OnPacket(ReceivedPacket packet) override {
    if (loop_) {
      return wsc::Error(wsc::ErrorCode::kNoRoute,
                        "loop: the packet passed through this server already, "
                        "or through too many servers");
    }
    return router_.Route({.frame = std::move(packet.frame),
                          .packet = std::move(packet.packet),
                          .reply = std::move(packet.reply),
                          .source = source_,
                          .via = via_,
                          .from_peer = from_peer_});
  }

  [[nodiscard]] SourceId source() const { return source_; }

 private:
  const Router& router_;
  const SourceId source_;
  const bool loop_;
  const bool from_peer_;
  const std::shared_ptr<const std::vector<std::string>> via_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_ROUTING_ROUTED_SESSION_H_

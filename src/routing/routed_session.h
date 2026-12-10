#ifndef WSC_SERVER_SRC_ROUTING_ROUTED_SESSION_H_
#define WSC_SERVER_SRC_ROUTING_ROUTED_SESSION_H_

#include <utility>

#include "absl/status/status.h"
#include "libwsc_server/packet_handler.h"
#include "src/routing/router.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// One WSC session as a source of the Router: routes its packets under its
// own source id, and takes the source out of the merges when the session
// ends (F-28).
class RoutedSession final : public PacketHandler {
 public:
  explicit RoutedSession(const Router& router)
      : router_(router), source_(router.AddSource()) {}
  ~RoutedSession() override { router_.RemoveSource(source_); }
  RoutedSession(const RoutedSession&) = delete;
  RoutedSession& operator=(const RoutedSession&) = delete;

  absl::Status OnPacket(ReceivedPacket packet) override {
    return router_.Route({.frame = std::move(packet.frame),
                          .packet = std::move(packet.packet),
                          .reply = std::move(packet.reply),
                          .source = source_});
  }

  [[nodiscard]] SourceId source() const { return source_; }

 private:
  const Router& router_;
  const SourceId source_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_ROUTING_ROUTED_SESSION_H_

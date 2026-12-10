#ifndef WSC_SERVER_LIBWSC_SERVER_TESTING_FAKE_PACKET_HANDLER_H_
#define WSC_SERVER_LIBWSC_SERVER_TESTING_FAKE_PACKET_HANDLER_H_

#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "libwsc_server/packet_handler.h"

namespace wsc_server {

// What a session handed to its FakePacketHandler; owned by the test, since
// the session owns the handler.
struct PacketHandlerLog {
  std::vector<ReceivedPacket> packets;
  absl::Status status;  // what OnPacket() returns
  int destroyed = 0;    // the session ended
};

// Records the packets of one session and answers each with `log.status`.
class FakePacketHandler final : public PacketHandler {
 public:
  explicit FakePacketHandler(PacketHandlerLog& log) : log_(log) {}
  ~FakePacketHandler() override { ++log_.destroyed; }
  FakePacketHandler(const FakePacketHandler&) = delete;
  FakePacketHandler& operator=(const FakePacketHandler&) = delete;

  absl::Status OnPacket(ReceivedPacket packet) override {
    log_.packets.push_back(std::move(packet));
    return log_.status;
  }

 private:
  PacketHandlerLog& log_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_LIBWSC_SERVER_TESTING_FAKE_PACKET_HANDLER_H_

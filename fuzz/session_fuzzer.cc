// libFuzzer target for a WSC session receiving one message: decode, the
// keepalive answer, the STATE_ERROR built from a decode error, the handler's
// result and the ACK. Property: no crash, and every reply the session sends
// decodes as a STATE_ANSWER or STATE_ERROR.

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <span>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc_server/session.h"
#include "libwsc_server/testing/fake_clock.h"
#include "libwsc_server/testing/fake_packet_handler.h"
#include "libwsc_server/testing/heap_frame_source.h"

namespace {

using wsc_server::SessionTransport;

class RecordingTransport final : public SessionTransport {
 public:
  void Send(std::span<const uint8_t> packet) override {
    sent.emplace_back(packet.begin(), packet.end());
  }
  void Close() override {}

  std::vector<std::vector<uint8_t>> sent;
};

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  wsc_server::FakeClock clock;
  RecordingTransport transport;
  wsc_server::PacketHandlerLog handled;
  // Odd sizes: the handler refuses the packet, so its error goes back at once.
  if (size % 2 == 1) {
    handled.status = wsc::Error(wsc::ErrorCode::kNoRoute, "no route");
  }
  wsc_server::HeapFrameSource frames;
  wsc_server::Session session(
      transport, std::make_unique<wsc_server::FakePacketHandler>(handled),
      clock);

  session.OnFrame(frames.AcquireCopy({data, size}).value(), {});
  for (const wsc_server::ReceivedPacket& received : handled.packets) {
    session.OnResult(received.packet.header, absl::OkStatus());  // ACK
    session.OnAnswer(received.packet.header, {.data = {1, 2, 3}});
    session.OnResult(received.packet.header,
                     wsc::Error(wsc::ErrorCode::kValidationFailed, "late"));
  }

  for (const std::vector<uint8_t>& reply : transport.sent) {
    const absl::StatusOr<wsc::Packet> packet = wsc::Decode(reply);
    if (!packet.ok() ||
        !(std::holds_alternative<wsc::StateAnswer>(packet->body) ||
          std::holds_alternative<wsc::StateError>(packet->body))) {
      std::abort();
    }
  }
  return 0;
}

#include "libwsc_server/session_host.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>

#include "gtest/gtest.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/testing/fake_clock.h"
#include "libwsc_server/testing/fake_packet_handler.h"

namespace wsc_server {
namespace {

class NullTransport final : public SessionTransport {
 public:
  void Send(std::span<const uint8_t> /*packet*/) override {}
  void Close() override {}
};

// Transports call Start() and Stop() from different threads, so Stop() may
// reach the strand first. The timer must then never start.
TEST(SessionHostTest, StartAfterStopLeavesNoTimerRunning) {
  asio::io_context io;
  FakeClock clock;
  PacketHandlerLog handled;
  auto host = std::make_shared<SessionHost>(
      std::make_unique<NullTransport>(),
      std::make_unique<FakePacketHandler>(handled), io.get_executor(), clock);
  const std::weak_ptr<SessionHost> weak = host;
  host->Stop();
  host->Start();
  host.reset();

  io.run_for(std::chrono::milliseconds(2500));  // past two timeout checks
  EXPECT_TRUE(io.stopped());                    // out of work: no timer left
  EXPECT_TRUE(weak.expired());
}

}  // namespace
}  // namespace wsc_server

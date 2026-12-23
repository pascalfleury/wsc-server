#ifndef WSC_SERVER_SRC_TRANSLATORS_SACN_SACN_INPUT_H_
#define WSC_SERVER_SRC_TRANSLATORS_SACN_SACN_INPUT_H_

#include <cstdint>
#include <memory>
#include <span>
#include <utility>
#include <vector>

#include "absl/container/flat_hash_set.h"
#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/value.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"
#include "src/memory/frame_pool.h"
#include "src/outputs/multicast_receiver.h"
#include "src/outputs/network_interfaces.h"
#include "src/platform/deadline_timer.h"
#include "src/routing/router.h"
#include "src/translators/sacn/sacn_receiver.h"
#include "src/translators/sacn/sacn_to_wsc.h"

namespace wsc_server {

struct SacnInputOptions {
  std::vector<SacnInputRoute> routes;  // F-32; each input universe is joined
  MulticastInterfaces interfaces;      // for the multicast joins
  uint16_t port = e131::kPort;         // 0: any free port (tests)
  absl::flat_hash_set<Uuid> own_cids;  // the server's sACN outputs
  Live<size_t> max_sources = 16;       // of each input universe
};

// The E1.31 input (F-30..F-33): one UDP socket on port 5568, joined to the
// multicast group of each routed universe and of each synchronisation
// address it meets; runs SacnReceiver and SacnToWsc on its own strand. Must
// outlive the io_context's run; destroy it only after the io_context has
// stopped.
class SacnInput final : private SacnUniverseSink {
 public:
  static absl::StatusOr<std::unique_ptr<SacnInput>> Create(
      const asio::any_io_executor& executor, const Clock& clock,
      const SacnInputOptions& options, const Router& router, FramePool& pool);

  // Starts receiving; call once.
  void Start() { socket_->Start(); }
  // Joins all groups on these from now on. Thread-safe.
  void SetInterfaces(MulticastInterfaces interfaces) {
    socket_->SetInterfaces(std::move(interfaces));
  }
  [[nodiscard]] uint16_t port() const { return socket_->port(); }

 private:
  SacnInput(asio::strand<asio::any_io_executor> strand, const Clock& clock,
            const SacnInputOptions& options, const Router& router,
            FramePool& pool);

  void Tick();

  void OnUniverse(uint16_t universe, uint8_t priority,
                  std::span<const uint8_t> slots) override {
    bridge_.OnUniverse(universe, priority, slots);
  }
  void OnUniverseLost(uint16_t universe) override {
    bridge_.OnUniverseLost(universe);
  }
  void OnSyncAddress(uint16_t sync_address) override;

  asio::strand<asio::any_io_executor> strand_;
  DeadlineTimer timer_;
  const Clock& clock_;
  SacnToWsc bridge_;
  SacnReceiver receiver_;
  std::unique_ptr<MulticastReceiver> socket_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_TRANSLATORS_SACN_SACN_INPUT_H_

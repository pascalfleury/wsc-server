#ifndef WSC_SERVER_SRC_TRANSLATORS_SACN_SACN_INPUT_H_
#define WSC_SERVER_SRC_TRANSLATORS_SACN_SACN_INPUT_H_

#include <array>
#include <cstdint>
#include <memory>
#include <set>
#include <span>
#include <vector>

#include "absl/container/flat_hash_set.h"
#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/value.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"
#include "src/memory/frame_pool.h"
#include "src/platform/deadline_timer.h"
#include "src/routing/router.h"
#include "src/translators/sacn/sacn_receiver.h"
#include "src/translators/sacn/sacn_to_wsc.h"

namespace wsc_server {

struct SacnInputOptions {
  std::vector<SacnInputRoute> routes;  // F-32; each input universe is joined
  // Interface for the multicast joins; 0.0.0.0 lets the OS choose.
  std::array<uint8_t, 4> interface_address{};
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
  void Start();
  // The network changed: joins all groups again, through new sockets, since
  // what a system does with the groups of an interface that goes and comes
  // back differs. Thread-safe.
  void JoinAgain();
  [[nodiscard]] uint16_t port() const { return port_; }
  // Multicast groups joined; call before Start().
  [[nodiscard]] size_t joined() const { return joined_; }

 private:
  SacnInput(asio::strand<asio::any_io_executor> strand,
            asio::ip::udp::socket socket, const Clock& clock,
            const SacnInputOptions& options, const Router& router,
            FramePool& pool);

  void Receive();
  void Tick();
  void Join(uint16_t universe);

  void OnUniverse(uint16_t universe, uint8_t priority,
                  std::span<const uint8_t> slots) override {
    bridge_.OnUniverse(universe, priority, slots);
  }
  void OnUniverseLost(uint16_t universe) override {
    bridge_.OnUniverseLost(universe);
  }
  void OnSyncAddress(uint16_t sync_address) override { Join(sync_address); }

  asio::strand<asio::any_io_executor> strand_;
  asio::ip::udp::socket socket_;
  // Sockets that only hold group joins: Linux allows 20 per socket
  // (igmp_max_memberships), and delivers every group joined on the host
  // to socket_.
  std::vector<asio::ip::udp::socket> members_;
  int opened_ = 0;             // counts the sockets
  std::set<uint16_t> groups_;  // universes wanted, joined or not
  size_t joined_ = 0;
  DeadlineTimer timer_;
  const Clock& clock_;
  asio::ip::address_v4 interface_;
  uint16_t port_;
  SacnToWsc bridge_;
  SacnReceiver receiver_;
  std::array<uint8_t, 1500> buffer_{};  // one Ethernet MTU
  asio::ip::udp::endpoint from_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_TRANSLATORS_SACN_SACN_INPUT_H_

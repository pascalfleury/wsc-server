#ifndef WSC_SERVER_SRC_OUTPUTS_SACN_SACN_DISCOVERY_H_
#define WSC_SERVER_SRC_OUTPUTS_SACN_SACN_DISCOVERY_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>

#include "absl/status/statusor.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/value.h"
#include "src/core/uuid.h"
#include "src/e131/e131.h"
#include "src/outputs/device_table.h"
#include "src/outputs/multicast_receiver.h"
#include "src/outputs/network_interfaces.h"
#include "src/outputs/sacn/sacn_sources.h"
#include "src/platform/deadline_timer.h"
#include "src/platform/ip_address.h"

namespace wsc_server {

struct SacnDiscoveryOptions {
  MulticastInterfaces interfaces;  // to listen on
  uint16_t port = e131::kPort;     // 0: any free port (tests)
  Live<size_t> max_sources = 256;
  // The server's own sACN output, which is not listed: its announcements come
  // back to this computer.
  std::optional<Uuid> own_cid = std::nullopt;
};

// Listens for the universe discovery packets of sACN sources and lists the
// sources in a DeviceTable. Sends nothing. Must outlive the io_context's run;
// destroy it only after the io_context has stopped.
class SacnDiscovery final {
 public:
  static absl::StatusOr<std::unique_ptr<SacnDiscovery>> Create(
      const asio::any_io_executor& executor, const Clock& clock,
      const SacnDiscoveryOptions& options, DeviceTable& devices);

  // Starts receiving; call once.
  void Start() { receiver_->Start(); }
  // Listens on these from now on. Thread-safe.
  void SetInterfaces(MulticastInterfaces interfaces) {
    receiver_->SetInterfaces(std::move(interfaces));
  }
  [[nodiscard]] uint16_t port() const { return receiver_->port(); }

 private:
  SacnDiscovery(asio::strand<asio::any_io_executor> strand, const Clock& clock,
                const SacnDiscoveryOptions& options, DeviceTable& devices);

  void OnDatagram(std::span<const uint8_t> datagram, const Ipv4Address& from,
                  absl::Time now);
  void Tick(absl::Time now);

  asio::strand<asio::any_io_executor> strand_;
  DeadlineTimer timer_;
  const Clock& clock_;
  const std::optional<Uuid> own_cid_;
  SacnSources sources_;
  std::unique_ptr<MulticastReceiver> receiver_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_SACN_SACN_DISCOVERY_H_

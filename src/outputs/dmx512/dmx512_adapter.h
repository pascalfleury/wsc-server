#ifndef WSC_SERVER_SRC_OUTPUTS_DMX512_DMX512_ADAPTER_H_
#define WSC_SERVER_SRC_OUTPUTS_DMX512_DMX512_ADAPTER_H_

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <span>

#include "absl/functional/any_invocable.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "src/metrics/metrics.h"
#include "src/platform/deadline_timer.h"
#include "src/routing/message.h"
#include "src/routing/output_adapter.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_stream.h"
#include "src/usb_dmx/api/dmx_ports.h"

namespace wsc_server {

// The USB DMX outputs that a DMX512 packet names: its universe, narrowed by
// its USB or SERIAL address. Fails with VALIDATION_FAILED (error.h).
absl::StatusOr<usb_dmx::PortSelector> PortsOf(const wsc::Packet& packet);

// DMX512 over USB DMX interfaces (USB_DMX.org, Output adapter): TD protocol
// DMX512 on iface USB or SERIAL. Each packet goes to the ports configured for
// its universe, narrowed by the TD address; each port has its own merge of
// sources (UniverseStream). Sees the hardware only as DmxPorts. Destroy it
// only after the io_context has stopped.
class Dmx512Adapter final : public OutputAdapter {
 public:
  // Counts into `metrics` under /outputs/dmx512; a stream's path has its
  // port_id (/info/usb_dmx) and universe.
  Dmx512Adapter(const asio::any_io_executor& executor, const Clock& clock,
                usb_dmx::DmxPortDirectory& ports, UniverseStreamConfig config,
                Metrics& metrics);

  [[nodiscard]] std::span<const wsc::Protocol> protocols() const override {
    return kProtocols;
  }
  [[nodiscard]] std::span<const wsc::Iface> ifaces() const override {
    return kIfaces;
  }

  // kBetterElsewhere for a universe without a port here, plugged or not.
  [[nodiscard]] Placement Place(const wsc::Packet& packet) const override;
  void Submit(Message message) override;
  void RemoveSource(SourceId source) override;

  // Runs `use` on the strand with each stream ("port <id>").
  void WithStreams(absl::AnyInvocable<void(std::span<const NamedStream>)> use);

 private:
  static constexpr std::array kProtocols = {wsc::Protocol::kDmx512};
  static constexpr std::array<wsc::Iface, 2> kIfaces = {wsc::Iface::kUsb,
                                                        wsc::Iface::kSerial};
  struct Stream {
    std::shared_ptr<usb_dmx::DmxPort> port;
    uint16_t universe_id;
    UniverseStream universe;
  };

  absl::Status Apply(const Message& message);
  void Tick();

  asio::strand<asio::any_io_executor> strand_;
  DeadlineTimer timer_;
  const Clock& clock_;
  usb_dmx::DmxPortDirectory& ports_;
  const UniverseStreamConfig config_;
  std::map<uint32_t, Stream> streams_;  // by port ID; on the strand
  Metrics& metrics_;
  Counter& applied_;
  Counter& rejected_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_DMX512_DMX512_ADAPTER_H_

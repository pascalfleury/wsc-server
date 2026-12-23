#ifndef WSC_SERVER_SRC_OUTPUTS_DMX512_DMX512_STREAMS_H_
#define WSC_SERVER_SRC_OUTPUTS_DMX512_DMX512_STREAMS_H_

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/time/time.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/metrics/metrics.h"
#include "src/shaping/source_id.h"
#include "src/shaping/universe_stream.h"
#include "src/shaping/universe_streams.h"
#include "src/usb_dmx/api/dmx_ports.h"

namespace wsc_server {

// DMX512 over USB DMX interfaces (USB_DMX.org, Output adapter): TD protocol
// DMX512 on iface USB or SERIAL. Each packet goes to the ports configured for
// its universe, narrowed by the TD address; each port has its own merge of
// sources (UniverseStream). Sees the hardware only as DmxPorts. Pure logic:
// the caller supplies the time and runs Tick(). Not thread-safe: lives on a
// strand.
class Dmx512Streams {
 public:
  using Config = UniverseStreamConfig;
  using Sender = usb_dmx::DmxPortDirectory;
  static constexpr std::string_view kName = "dmx512";  // in metric paths
  static constexpr bool kSendsEvents = false;
  static constexpr std::array kProtocols = {wsc::Protocol::kDmx512};
  static constexpr std::array<wsc::Iface, 2> kIfaces = {wsc::Iface::kUsb,
                                                        wsc::Iface::kSerial};

  // A stream's counters are under /outputs/dmx512/streams, by its port_id
  // (/info/usb_dmx) and universe.
  Dmx512Streams(UniverseStreamConfig config, usb_dmx::DmxPortDirectory& ports,
                Metrics& metrics)
      : ports_(ports),
        streams_(std::move(config), std::string(kName), metrics) {}

  // False for a universe without a port here, plugged or not; a bad packet
  // is here, to get its error. Thread-safe.
  static bool Reaches(const usb_dmx::DmxPortDirectory& ports,
                      const wsc::Packet& packet);
  // Applies a STREAM_CHANNELS packet. NO_ROUTE when no port plays the
  // universe, or when its ports are unplugged: then the levels are applied
  // anyway and go out on replug.
  absl::Status Apply(SourceId source, const wsc::Packet& packet);
  // Takes the source out of every stream; a port whose stream is released is
  // given back.
  void Remove(SourceId source);
  // Each stream, for its locked ranges (D-23). All ports of a universe share
  // their name, "all": a port's number may be another's after a restart.
  std::vector<UniverseStream*> Universes() { return streams_.Universes(); }
  // Sends every stream that is due; returns the next deadline.
  absl::Time Tick(absl::Time now);

 private:
  // By port ID.
  using Streams = UniverseStreams<uint32_t, std::shared_ptr<usb_dmx::DmxPort>>;

  usb_dmx::DmxPortDirectory& ports_;
  Streams streams_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_DMX512_DMX512_STREAMS_H_

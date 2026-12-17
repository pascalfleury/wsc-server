#ifndef WSC_SERVER_SRC_TRANSLATORS_SACN_SACN_TO_WSC_H_
#define WSC_SERVER_SRC_TRANSLATORS_SACN_SACN_TO_WSC_H_

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

#include "absl/container/flat_hash_map.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/memory/frame_pool.h"
#include "src/routing/router.h"
#include "src/shaping/source_id.h"

namespace wsc_server {

// Where one E1.31 input universe goes (F-32): the Transport Descriptor and
// universe of the STREAM_CHANNELS packets made from it.
struct SacnInputRoute {
  uint16_t input_universe;
  uint16_t output_universe;
  wsc::Protocol protocol;
  wsc::Iface iface;
  wsc::AddrType addr_type;
  std::vector<uint8_t> addr_data;
  bool multicast;  // the MC flag

  friend bool operator==(const SacnInputRoute&,
                         const SacnInputRoute&) = default;
};

// Reads "<in>:[<output>/]<out>[@a.b.c.d[:port]]". <output> is sacn (the
// default), artnet or dmx512 (every USB DMX port with that universe, no
// address). Without an address: sACN multicast, Art-Net to every node.
absl::StatusOr<SacnInputRoute> ParseSacnInputRoute(std::string_view text);

// Turns each resolved E1.31 universe into a WSC STREAM_CHANNELS packet with
// its route's Transport Descriptor and the winning sACN priority as the TD
// PRIORITY, in a pooled Frame, and routes it as a session would (D-04). Each
// route is one source for the arbiters; it has no return path. Not
// thread-safe: lives on the E1.31 input's strand.
class SacnToWsc {
 public:
  SacnToWsc(std::vector<SacnInputRoute> routes, const Router& router,
            FramePool& pool);

  // The universe's levels from channel 1 (SacnUniverseSink).
  void OnUniverse(uint16_t universe, uint8_t priority,
                  std::span<const uint8_t> slots);
  // The universe's sACN sources are all gone: its routes leave the merges.
  void OnUniverseLost(uint16_t universe);

  // The configured input universes, each once.
  [[nodiscard]] std::vector<uint16_t> universes() const;

 private:
  struct Route {
    SacnInputRoute config;
    SourceId source;
  };

  void Forward(const Route& route, uint8_t priority,
               std::span<const uint8_t> slots);
  // Encodes `packet` into a pooled Frame, decodes it from there, routes it.
  absl::Status Inject(const wsc::Packet& packet, SourceId source);

  const Router& router_;
  FramePool& pool_;
  absl::flat_hash_map<uint16_t, std::vector<Route>> routes_;  // by input
  uint32_t last_id_ = 0;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_TRANSLATORS_SACN_SACN_TO_WSC_H_

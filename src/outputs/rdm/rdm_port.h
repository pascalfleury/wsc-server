#ifndef WSC_SERVER_SRC_OUTPUTS_RDM_RDM_PORT_H_
#define WSC_SERVER_SRC_OUTPUTS_RDM_RDM_PORT_H_

#include <array>
#include <compare>
#include <cstdint>

#include "absl/time/time.h"
#include "src/rdm/rdm.h"

namespace wsc_server {

// A line of RDM devices: a port of an Art-Net gateway.
struct RdmPort {
  std::array<uint8_t, 4> ip{};
  uint16_t port_address = 0;

  friend auto operator<=>(const RdmPort&, const RdmPort&) = default;
};

struct RdmDevice {
  rdm::Uid uid;
  RdmPort port;
  absl::Time last_seen;  // when its gateway last listed it
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_RDM_RDM_PORT_H_

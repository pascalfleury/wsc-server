#ifndef WSC_SERVER_SRC_TRANSLATORS_OSC_OSC_TO_WSC_H_
#define WSC_SERVER_SRC_TRANSLATORS_OSC_OSC_TO_WSC_H_

#include <array>
#include <cstdint>
#include <span>

#include "src/feedback/feedback.h"
#include "src/osc/osc.h"
#include "src/outputs/osc/osc_map.h"
#include "src/platform/ip_address.h"

namespace wsc_server {

// The feedback for an OSC message from the IPv4 address `from` (F-40): as
// the cue or parameter of the first entry of the OSC output's target map
// that sends this path, else as the WSC address that the output sends so
// without an entry, else as the OSC message itself.
Feedback OscToWsc(const Ipv4Address& from, const osc::Message& message,
                  std::span<const OscMapping> map);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_TRANSLATORS_OSC_OSC_TO_WSC_H_

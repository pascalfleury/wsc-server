#ifndef WSC_SERVER_SRC_OUTPUTS_OSC_OSC_QUERY_H_
#define WSC_SERVER_SRC_OUTPUTS_OSC_OSC_QUERY_H_

#include <cstddef>

#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "src/common/config_error.h"
#include "src/common/host_port.h"

// The client side of OSCQuery (github.com/Vidvox/OSCQueryProposal): a device
// tells over HTTP which OSC methods it has.
namespace wsc_server {

// What the methods of one device may take as JSON text: a device decides how
// many it has, and an entry of the device table has to fit in one answer.
inline constexpr size_t kMaxOscMethodBytes = size_t{32} * 1024;

// What the device table says about a device: `host_info`, its answer to
// ?HOST_INFO, as "osc_ip", "osc_port" and "osc_transport"; and from `root`,
// its answer to "/", "methods": [{"path", "type", "access", "range",
// "description"}], without their values. "methods_left_out" counts those over
// kMaxOscMethodBytes. Takes any JSON: what has the wrong type is left out.
config::Json OscQueryDetails(const config::Json& host_info,
                             const config::Json& root);

// Asks the device at `server`. Blocks: `timeout` is for the connection, and
// again for each of its two answers.
absl::StatusOr<config::Json> FetchOscQuery(const HostPort& server,
                                           absl::Duration timeout);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_OSC_OSC_QUERY_H_

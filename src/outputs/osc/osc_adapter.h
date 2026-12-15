#ifndef WSC_SERVER_SRC_OUTPUTS_OSC_OSC_ADAPTER_H_
#define WSC_SERVER_SRC_OUTPUTS_OSC_OSC_ADAPTER_H_

#include "src/outputs/osc/osc_streams.h"
#include "src/outputs/streams_adapter.h"

namespace wsc_server {

// The OSC output adapter, over UDP.
using OscAdapter = StreamsAdapter<OscStreams>;

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_OSC_OSC_ADAPTER_H_

#ifndef WSC_SERVER_SRC_OUTPUTS_SACN_SACN_ADAPTER_H_
#define WSC_SERVER_SRC_OUTPUTS_SACN_SACN_ADAPTER_H_

#include "src/outputs/sacn/sacn_streams.h"
#include "src/outputs/streams_adapter.h"

namespace wsc_server {

// The sACN (E1.31) output adapter.
using SacnAdapter = StreamsAdapter<SacnStreams>;

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_SACN_SACN_ADAPTER_H_

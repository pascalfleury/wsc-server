#ifndef WSC_SERVER_SRC_OUTPUTS_DMX512_DMX512_ADAPTER_H_
#define WSC_SERVER_SRC_OUTPUTS_DMX512_DMX512_ADAPTER_H_

#include "src/outputs/dmx512/dmx512_streams.h"
#include "src/outputs/streams_adapter.h"

namespace wsc_server {

// The DMX512 output adapter, over USB DMX interfaces.
using Dmx512Adapter = StreamsAdapter<Dmx512Streams>;

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_DMX512_DMX512_ADAPTER_H_

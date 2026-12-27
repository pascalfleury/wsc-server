#ifndef WSC_SERVER_SRC_OUTPUTS_ARTNET_ARTNET_ADAPTER_H_
#define WSC_SERVER_SRC_OUTPUTS_ARTNET_ARTNET_ADAPTER_H_

#include "src/outputs/artnet/artnet_streams.h"
#include "src/outputs/streams_adapter.h"

namespace wsc_server {

// The Art-Net output adapter (ArtDmx, ArtSync, ArtTimeCode).
using ArtNetAdapter = StreamsAdapter<ArtNetStreams>;

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_ARTNET_ARTNET_ADAPTER_H_

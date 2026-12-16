#ifndef WSC_SERVER_SRC_OUTPUTS_MIDI_MIDI_ADAPTER_H_
#define WSC_SERVER_SRC_OUTPUTS_MIDI_MIDI_ADAPTER_H_

#include "src/outputs/midi/midi_streams.h"
#include "src/outputs/streams_adapter.h"

namespace wsc_server {

// The MIDI output adapter, with MSC and MTC.
using MidiAdapter = StreamsAdapter<MidiStreams>;

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_MIDI_MIDI_ADAPTER_H_

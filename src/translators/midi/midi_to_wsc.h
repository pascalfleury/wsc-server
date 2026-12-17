#ifndef WSC_SERVER_SRC_TRANSLATORS_MIDI_MIDI_TO_WSC_H_
#define WSC_SERVER_SRC_TRANSLATORS_MIDI_MIDI_TO_WSC_H_

#include <cstdint>
#include <span>

#include "src/feedback/feedback.h"
#include "src/midi/midi.h"
#include "src/outputs/midi/midi_map.h"

namespace wsc_server {

// The feedback for a message received on MIDI port `port` (F-40): as the cue
// or parameter of the first entry of the MIDI output's target map that sends
// it, else a cue for MSC as the output sends it without an entry, else as
// the MIDI message itself.
Feedback MidiToWsc(uint8_t port, const midi::Event& event,
                   std::span<const MidiMapping> map);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_TRANSLATORS_MIDI_MIDI_TO_WSC_H_

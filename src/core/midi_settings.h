#ifndef WSC_SERVER_SRC_CORE_MIDI_SETTINGS_H_
#define WSC_SERVER_SRC_CORE_MIDI_SETTINGS_H_

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "src/config/config_error.h"
#include "src/outputs/midi/midi_map.h"

namespace wsc_server {

// The JSON Schemas of MIDI port numbers and of the output's target map
// (CONFIG.org).
config::Json MidiPortsSchema(std::string_view description);
config::Json MidiMapSchema();

// Port names by number. `ports` passed the schema; adds what else is wrong
// to `errors`, with paths below `at`, and leaves those ports out.
std::map<uint8_t, std::string> ReadMidiPorts(
    const config::Json& ports, std::string_view at,
    std::vector<config::ValueError>& errors);

// The same for the entries of `map`.
std::vector<MidiMapping> ReadMidiMap(const config::Json& map,
                                     std::string_view at,
                                     std::vector<config::ValueError>& errors);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_CORE_MIDI_SETTINGS_H_

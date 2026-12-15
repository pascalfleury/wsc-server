#ifndef WSC_SERVER_SRC_CORE_OSC_SETTINGS_H_
#define WSC_SERVER_SRC_CORE_OSC_SETTINGS_H_

#include <string_view>
#include <vector>

#include "src/config/config_error.h"
#include "src/outputs/osc/osc_map.h"

namespace wsc_server {

// The JSON Schema of the OSC output's target map (CONFIG.org, "Target map").
config::Json OscMapSchema();

// The entries of `map`, which passed the schema. Adds what else is wrong to
// `errors`, with paths below `at`, and leaves those entries out.
std::vector<OscMapping> ReadOscMap(const config::Json& map, std::string_view at,
                                   std::vector<config::ValueError>& errors);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_CORE_OSC_SETTINGS_H_

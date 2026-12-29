#ifndef WSC_SERVER_SRC_APP_INFO_SCHEMA_H_
#define WSC_SERVER_SRC_APP_INFO_SCHEMA_H_

#include "src/common/config_error.h"

// The JSON Schemas of the info nodes that src/app/info.h registers, one per
// node, so that a client can show each value with its description. Nothing
// checks the values against them at run time; the tests do.
namespace wsc_server::info_schema {

config::Json Metrics();
config::Json Server();
config::Json Config();
config::Json Interfaces();
config::Json Sessions();
config::Json UsbDmx();
config::Json Midi();
config::Json Rdm();
config::Json Placement();
config::Json Peers();
config::Json Wsc();
config::Json Artnet();
config::Json Dmx512();
config::Json Osc();
config::Json Sacn();

}  // namespace wsc_server::info_schema

#endif  // WSC_SERVER_SRC_APP_INFO_SCHEMA_H_

#ifndef WSC_SERVER_SRC_APP_SETTINGS_H_
#define WSC_SERVER_SRC_APP_SETTINGS_H_

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "src/config/config_store.h"
#include "src/feedback/feedback_router.h"
#include "src/outputs/midi/midi_map.h"
#include "src/outputs/osc/osc_map.h"
#include "src/rdmnet/broker_finder.h"
#include "src/shaping/universe_merge.h"
#include "src/shaping/universe_stream.h"
#include "src/translators/sacn/sacn_to_wsc.h"
#include "src/usb_dmx/usb_dmx_config.h"

namespace wsc_server {

// The cfg values the App runs with (CONFIG.org, "Node map"), read once at
// start. /server/name is not here: it applies live, read from the store.
// Caps on what clients and devices on the network can make the server
// hold (/limits).
struct Limits {
  int connections = 256;       // WebSockets and peer connections at once
  int idle_s = 10;             // a connection without a session is closed after
  int next_hop_silence_s = 5;  // a silent next hop's link is closed after
  int osc_path_bytes = 256;    // longer OSC paths in are dropped
  int streams = 1024;          // per sACN and Art-Net output
  int rdm_devices = 4096;      // from Art-Net, and from RDMnet
  int stream_counters = 4096;  // streams with counters of their own
  int artnet_nodes = 1024;     // that answer ArtPoll
  int mdns_services = 64;      // per mDNS search: peers, RDMnet Brokers, OSC
  int sacn_sources = 16;       // per input universe
  int sacn_discovered = 256;   // sources that announce their universes
  int feedback_events = 1024;  // waiting, per console
  int feedback_params = 4096;  // remembered, per console
  int feedback_queue = 4096;   // messages not handed to the consoles yet
  int rdmnet_commands = 4096;  // waiting for an answer
};

struct Settings {
  uint16_t port = 4515;       // ws://host:port/ws; 0 = any free port
  uint16_t api_port = 4516;   // the JSON API; 0 = any free port
  std::string bind_address;   // empty = all interfaces
  int max_event_streams = 4;  // clients on /api/v1/events at once
  // The sACN output's merge of several sources and its loss action
  // (D-22, D-23).
  Arbitration sacn_arbitration = Arbitration::kPriorityHtp;
  LossAction sacn_loss_action = LossAction::kHold;
  // Channel range tables per universe of each output (D-23, F-29).
  RangeTables sacn_ranges;
  RangeTables artnet_ranges;
  RangeTables dmx512_ranges;
  // Where OSC messages go, by WSC address (D-24).
  std::vector<OscMapping> osc_map;
  // MIDI port names by the consoles' port_index, and what goes there.
  std::map<uint8_t, std::string> midi_ports;
  std::vector<MidiMapping> midi_map;
  // Feedback (F-40): the MIDI inputs by port number, the UDP port that
  // listens for OSC (0: none), and which sessions get what.
  std::map<uint8_t, std::string> midi_inputs;
  uint16_t osc_input_port = 0;
  std::vector<FeedbackRoute> feedback_routes;
  // The same for the Art-Net output, whether it sends ArtSync, and whether
  // it follows Art-Net 4 to the letter (D-38).
  Arbitration artnet_arbitration = Arbitration::kPriorityHtp;
  LossAction artnet_loss_action = LossAction::kHold;
  bool artnet_enabled = true;
  bool artnet_sync = false;
  bool artnet_strict = false;
  int artnet_poll_ms = 2500;
  // RDM, and the Art-Net Port-Addresses it leaves alone.
  bool rdm_enabled = false;
  std::set<uint16_t> rdm_excluded;
  // The RDMnet scope, and its Broker; none: found through DNS-SD.
  std::string rdmnet_scope = "default";
  std::optional<rdmnet::BrokerHost> rdmnet_broker = std::nullopt;
  // E1.31 input (F-30..F-33); none: no sACN input socket.
  std::vector<SacnInputRoute> sacn_input;
  std::array<uint8_t, 4> sacn_input_interface{};  // 0.0.0.0: OS default
  // USB DMX devices and their universes (D-36); none: devices are listed
  // but never written to.
  usb_dmx::UsbDmxConfig usb_dmx;
  std::string wsc_next;  // ws://host:port; empty: no next hop (D-46)
  std::vector<std::string> wsc_peers;  // JSON APIs of peers, host:port
  bool wsc_find_peers = true;          // and those that mDNS announces
  // Looks for the devices behind the server (F-53), and how often it asks an
  // OSCQuery device again for its methods.
  bool discovery_enabled = true;
  int osc_refresh_s = 60;
  int osc_timeout_ms = 2000;  // for its connection, and for each answer
  Limits limits;
};

// Registers the nodes of Settings, with `flags` the cfg values the command
// line set. A rejected flag fails with the reasons in the message.
absl::Status RegisterSettings(config::ConfigStore& store,
                              const config::Json& flags);

// The values of the nodes RegisterSettings added, from `cfg`, an effective
// cfg tree.
absl::StatusOr<Settings> ReadSettings(const config::Json& cfg);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_APP_SETTINGS_H_

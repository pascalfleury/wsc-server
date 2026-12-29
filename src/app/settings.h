#ifndef WSC_SERVER_SRC_APP_SETTINGS_H_
#define WSC_SERVER_SRC_APP_SETTINGS_H_

#include <array>
#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "src/app/osc_settings.h"
#include "src/app/universe_settings.h"
#include "src/config/config_store.h"
#include "src/config/param.h"
#include "src/feedback/feedback_router.h"
#include "src/outputs/midi/midi_map.h"
#include "src/outputs/osc/osc_map.h"
#include "src/platform/net_interfaces.h"
#include "src/rdmnet/broker_finder.h"
#include "src/shaping/universe_map.h"
#include "src/shaping/universe_merge.h"
#include "src/shaping/universe_stream.h"
#include "src/translators/sacn/sacn_to_wsc.h"
#include "src/usb_dmx/usb_dmx_config.h"

namespace wsc_server {

// The settings that apply while the server runs (D-48). Those of /limits cap
// what clients and devices on the network can make the server hold; a lowered
// one refuses new things and drops nothing.
struct LiveSettings {
  // The rates of an output (F-24): of each universe of the DMX family, of each
  // parameter of an event output.
  static config::NumberParam::Spec UniverseMaxRate(std::string_view path) {
    return {.path = path,
            .initial = 44,  // the most that a full universe has on a DMX line
            .min = 1,
            .max = 44,
            .description =
                "Frames a second that a universe is sent at most; of updates "
                "that come faster, only the latest is sent. An Open DMX "
                "interface sends 30 at most.",
            .unit = "Hz"};
  }
  static config::NumberParam::Spec UniverseMinRate(std::string_view path) {
    return {.path = path,
            .initial = 1,  // sACN receivers give up after 2.5 s
            .min = 1,
            .max = 44,
            .description =
                "Frames a second that a universe is sent at least: without "
                "news, its last levels are repeated. Not above the maximum "
                "rate.",
            .unit = "Hz"};
  }
  static config::FlagParam::Spec PartialDmx(std::string_view path) {
    return {.path = path,
            .initial = false,  // what most receivers expect (D-27)
            .description =
                "Send channels 1 up to the highest that was written instead "
                "of all 512; what a receiver does with the others is up to "
                "it. Art-Net sends an even number, a USB widget 24 at least."};
  }
  static config::NumberParam::Spec EventMaxRate(std::string_view path) {
    return {.path = path,
            .initial = 250,
            .min = 0,
            .max = 1000,
            .description =
                "Messages a second at most; 0: no limit. Of the updates of a "
                "parameter that come faster, only the latest is sent. The "
                "cues of a destination wait in order.",
            .unit = "Hz"};
  }
  static config::NumberParam::Spec EventMinRate(std::string_view path) {
    return {.path = path,
            .initial = 0,
            .min = 0,
            .max = 1000,
            .description =
                "Times a second that the last value of a parameter is "
                "repeated, while the client that set it is connected; 0: "
                "never. Cues are not repeated. Not above the maximum rate.",
            .unit = "Hz"};
  }

  std::vector<config::LiveParam*> all;  // first: the others add themselves
  config::ValueParam<std::string> name{
      all,
      {.path = "/server/name",
       .initial = HostName(),
       .schema = {{"type", "string"},
                  {"minLength", 1},
                  {"maxLength", 63},  // a DNS-SD instance name (F-03, F-60)
                  {"description",
                   "Display name of the server; clients identify servers by "
                   "ID, not by name."}}}};
  // On, as in the reference server; the spec leaves it open ("MAY").
  config::FlagParam keepalive_id{
      all,
      {.path = "/server/keepalive_id",
       .initial = true,
       .description =
           "Name the server ID in the answers to the keepalives of WSC "
           "clients. Off: they carry no data; mDNS and the JSON API name the "
           "ID all the same."}};
  config::ValueParam<std::vector<std::string>> interfaces{
      all,
      {.path = "/server/interfaces",
       .initial = {},
       .schema = {{"type", "array"},
                  {"maxItems", 64},
                  {"items",
                   {{"type", "string"},
                    {"minLength", 1},
                    {"maxLength", 255},
                    {"description", "The name of a network interface."}}},
                  {"description",
                   "Names of the network interfaces to use for the outputs "
                   "(/info/interfaces lists them); empty: all. Applies within "
                   "seconds, without a restart."}}}};
  config::Param<int> connections{
      all,
      {.path = "/limits/connections",
       .initial = 256,
       .min = 1,
       .max = 4096,
       .description = "WebSockets and WebRTC peer connections at once; one "
                      "more is closed."}};
  config::Param<absl::Duration> idle{
      all,
      absl::Seconds(1),
      {.path = "/limits/idle_timeout",
       .initial = 10,
       .min = 1,
       .max = 3600,
       .description = "Time after which a connection that has started no "
                      "WSC session is closed.",
       .unit = "s"}};
  config::Param<absl::Duration> next_hop_silence{
      all,
      absl::Seconds(1),
      {.path = "/limits/next_hop_silence",
       .initial = 5,
       .min = 1,
       .max = 600,
       .description =
           "Time the next hop may stay silent, not even answering "
           "keepalives, before the link to it is closed and opened again.",
       .unit = "s"}};
  config::Param<size_t> osc_path_length{
      all,
      {.path = "/limits/osc_path_length",
       .initial = 256,
       .min = 16,
       .max = 8192,
       .description = "Length of the longest OSC path the OSC input takes; "
                      "each path is kept per console as feedback.",
       .unit = "B"}};
  config::Param<size_t> streams{
      all,
      {.path = "/limits/streams",
       .initial = 1024,
       .min = 1,
       .max = 65536,
       .description = "Streams (destination and universe) of each of the sACN "
                      "and Art-Net outputs, and parameters of the OSC output, "
                      "at once; one more is refused with CONFIG_ERROR."}};
  config::Param<size_t> rdm_devices{
      all,
      {.path = "/limits/rdm_devices",
       .initial = 4096,
       .min = 1,
       .max = 65536,
       .description =
           "RDM devices the server holds from Art-Net gateways, and from "
           "RDMnet gateways; a table that would make more is dropped."}};
  config::Param<size_t> stream_counters{
      all,
      {.path = "/limits/stream_counters",
       .initial = 4096,
       .min = 1,
       .max = 1048576,
       .description = "Output streams with counters of their own in "
                      "/info/metrics, kept after the stream ends; further "
                      "streams count together under \"other\"."}};
  config::Param<size_t> artnet_nodes{
      all,
      {.path = "/limits/artnet_nodes",
       .initial = 1024,
       .min = 1,
       .max = 65536,
       .description = "Art-Net nodes the server keeps from their ArtPollReply; "
                      "one more is left out until another falls silent."}};
  config::Param<size_t> mdns_services{
      all,
      {.path = "/limits/mdns_services",
       .initial = 64,
       .min = 1,
       .max = 4096,
       .description =
           "Services each mDNS search keeps: peers, RDMnet Brokers and OSC "
           "devices; one more is left out until another goes."}};
  config::Param<size_t> universe_sources{
      all,
      {.path = "/limits/universe_sources",
       .initial = 8,
       .min = 1,
       .max = 256,
       .description = "Sources (sessions and sACN input routes) of each "
                      "universe of the sACN, Art-Net and USB DMX outputs at "
                      "once; one more is refused."}};
  config::Param<size_t> sacn_sources{
      all,
      {.path = "/limits/sacn_sources",
       .initial = 16,
       .min = 1,
       .max = 1024,
       .description = "sACN sources of each input universe at once; packets "
                      "from one more are dropped."}};
  config::Param<size_t> sacn_discovered{
      all,
      {.path = "/limits/sacn_discovered",
       .initial = 256,
       .min = 1,
       .max = 4096,
       .description = "sACN sources listed from their universe discovery; one "
                      "more is left out until another falls silent."}};
  config::Param<size_t> feedback_events{
      all,
      {.path = "/limits/feedback_events",
       .initial = 1024,
       .min = 1,
       .max = 65536,
       .description = "Feedback events that wait for each console that does "
                      "not keep up; further ones are dropped."}};
  config::Param<size_t> feedback_params{
      all,
      {.path = "/limits/feedback_params",
       .initial = 4096,
       .min = 1,
       .max = 65536,
       .description = "Feedback parameters whose latest value is kept for each "
                      "console; further ones are dropped."}};
  config::Param<int> feedback_queue{
      all,
      {.path = "/limits/feedback_queue",
       .initial = 4096,
       .min = 1,
       .max = 65536,
       .description = "Feedback messages that wait to be handed to the "
                      "consoles; further ones are dropped."}};
  config::Param<size_t> rdmnet_commands{
      all,
      {.path = "/limits/rdmnet_commands",
       .initial = 4096,
       .min = 1,
       .max = 65536,
       .description = "RDM commands sent through RDMnet that wait for an "
                      "answer; past that, the oldest is forgotten."}};
  config::RateParam sacn_max_rate{all,
                                  UniverseMaxRate("/outputs/sacn/max_rate")};
  config::RateParam sacn_min_rate{all,
                                  UniverseMinRate("/outputs/sacn/min_rate")};
  config::FlagParam sacn_partial{all, PartialDmx("/outputs/sacn/partial_dmx")};
  UniverseSettings sacn_universes{all, "/outputs/sacn/universes", sacn_max_rate,
                                  sacn_min_rate, sacn_partial};
  config::RateParam artnet_max_rate{
      all, UniverseMaxRate("/outputs/artnet/max_rate")};
  config::RateParam artnet_min_rate{
      all, UniverseMinRate("/outputs/artnet/min_rate")};
  config::FlagParam artnet_partial{all,
                                   PartialDmx("/outputs/artnet/partial_dmx")};
  UniverseSettings artnet_universes{all, "/outputs/artnet/universes",
                                    artnet_max_rate, artnet_min_rate,
                                    artnet_partial};
  config::RateParam dmx512_max_rate{
      all, UniverseMaxRate("/outputs/dmx512/max_rate")};
  config::RateParam dmx512_min_rate{
      all, UniverseMinRate("/outputs/dmx512/min_rate")};
  config::FlagParam dmx512_partial{all,
                                   PartialDmx("/outputs/dmx512/partial_dmx")};
  UniverseSettings dmx512_universes{all, "/outputs/dmx512/universes",
                                    dmx512_max_rate, dmx512_min_rate,
                                    dmx512_partial};
  config::RateParam osc_max_rate{all, EventMaxRate("/outputs/osc/max_rate")};
  config::RateParam osc_min_rate{all, EventMinRate("/outputs/osc/min_rate")};
  config::RateParam midi_max_rate{all, EventMaxRate("/outputs/midi/max_rate")};
  config::RateParam midi_min_rate{all, EventMinRate("/outputs/midi/min_rate")};
  // shortcut: the OSC output sends no bundles and does not read this,
  // until it writes them (PLAN.org, phase 12).
  config::ValueParam<config::Json> osc_targets{
      all,
      {.path = "/outputs/osc/targets",
       .initial = config::Json::object(),
       .schema = OscTargetsSchema()}};
  config::Param<absl::Duration> artnet_poll{
      all,
      absl::Milliseconds(1),
      {.path = "/outputs/artnet/poll_interval",
       .initial = 2500,
       .min = 1000,
       .max = 10000,
       .description =
           "Time between two ArtPolls, which ask the nodes who they are. "
           "Art-Net 4 asks for 2.5 to 3 seconds. A node that is silent for "
           "two of them and half a second is gone.",
       .unit = "ms"}};
  config::Param<absl::Duration> osc_refresh{
      all,
      absl::Seconds(1),
      {.path = "/discovery/osc_refresh",
       .initial = 60,
       .min = 5,
       .max = 86400,
       .description = "Time after which an OSCQuery device is asked again "
                      "for its methods.",
       .unit = "s"}};
  config::Param<absl::Duration> osc_timeout{
      all,
      absl::Milliseconds(1),
      {.path = "/discovery/osc_timeout",
       .initial = 2000,
       .min = 100,
       .max = 30000,
       .description = "Time that an OSCQuery device has to take the "
                      "connection, and again for each of its two answers.",
       .unit = "ms"}};
};

// The cfg values the App runs with (CONFIG.org, "Node map"), read once at
// start. Those that apply live are in LiveSettings.
struct Settings {
  uint16_t port = 4515;       // ws://host:port/ws; 0 = any free port
  uint16_t api_port = 4516;   // the JSON API; 0 = any free port
  std::string bind_address;   // empty = all interfaces
  int max_event_streams = 4;  // clients on /api/v1/events at once
  // Names of the JSON API's host besides those that it takes by itself.
  std::vector<std::string> api_hosts;
  // The sACN output's merge of several sources and its loss action
  // (D-22, D-23).
  Arbitration sacn_arbitration = Arbitration::kPriorityHtp;
  LossAction sacn_loss_action = LossAction::kHold;
  bool sacn_enabled = true;
  // Channel range tables per universe of each output (D-23, F-29).
  RangeTables sacn_ranges;
  RangeTables artnet_ranges;
  RangeTables dmx512_ranges;
  // The numbers of single universes on the network, where they are not those
  // of the consoles (D-53).
  UniverseMap sacn_send_as;
  UniverseMap artnet_send_as;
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
  bool artnet_rdm = true;  // where artnet_enabled and rdm_enabled
  // RDM, and the Art-Net Port-Addresses it leaves alone.
  bool rdm_enabled = false;
  std::set<uint16_t> rdm_excluded;
  // The RDMnet scope, and its Broker; none: found through DNS-SD.
  std::string rdmnet_scope = "default";
  std::optional<rdmnet::BrokerHost> rdmnet_broker = std::nullopt;
  // E1.31 input (F-30..F-33); none or off: no sACN input socket. Off, it
  // does not look for sACN sources either.
  std::vector<SacnInputRoute> sacn_input;
  bool sacn_input_enabled = true;
  // USB DMX devices and their universes (D-36); none: devices are listed
  // but never written to.
  usb_dmx::UsbDmxConfig usb_dmx;
  std::string wsc_next;  // ws://host:port; empty: no next hop (D-46)
  std::vector<std::string> wsc_peers;  // JSON APIs of peers, host:port
  bool wsc_find_peers = true;          // and those that mDNS announces
  // Looks for the devices behind the server (F-53).
  bool discovery_enabled = true;
};

// Keys of cfg that earlier versions had, and what they are called now.
std::map<std::string, std::string> RenamedSettings();

// Registers the nodes of Settings, with `flags` the cfg values the command
// line set, and those of `live`, which follows the store from now on and must
// outlive it. A rejected flag fails with the reasons in the message.
absl::Status RegisterSettings(config::ConfigStore& store,
                              const config::Json& flags, LiveSettings& live);

// The values of the nodes RegisterSettings added, from `cfg`, an effective
// cfg tree.
absl::StatusOr<Settings> ReadSettings(const config::Json& cfg);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_APP_SETTINGS_H_

#include "src/app/settings.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/strip.h"
#include "src/app/feedback_settings.h"
#include "src/app/midi_settings.h"
#include "src/app/osc_settings.h"
#include "src/common/config_error.h"
#include "src/common/host_port.h"
#include "src/config/json_pointer.h"
#include "src/platform/ip_address.h"
#include "src/platform/net_interfaces.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server {
namespace {

using config::Json;
using config::ValueError;

// The universe numbers of an output.
struct Universes {
  int first;
  int last;
};
constexpr Universes kSacnUniverses = {.first = 1, .last = 63999};
constexpr Universes kPortAddresses = {.first = 0,
                                      .last = 32767};  // Art-Net, 15 bits
constexpr Universes kWscUniverses = {.first = 0, .last = 65535};

// Applies at the next restart (D-40).
Json Restart(Json schema) {
  schema["x-restart"] = true;
  return schema;
}

// Applies at the next restart, which then also restarts the JSON API.
Json RestartsApi(Json schema) {
  schema["x-restart-api"] = true;
  return schema;
}

Json WithErrorCodes(Json schema, Json codes) {
  schema["x-error-codes"] = std::move(codes);
  return schema;
}

Json Object(Json properties) {
  return {{"type", "object"},
          {"additionalProperties", false},
          {"properties", std::move(properties)}};
}

Json Port(std::string_view description) {
  return Restart({{"type", "integer"},
                  {"minimum", 0},
                  {"maximum", 65535},
                  {"description", description}});
}

// An integer limit from `minimum` to `maximum`.
Json Count(int minimum, int maximum, std::string_view description) {
  return Restart({{"type", "integer"},
                  {"minimum", minimum},
                  {"maximum", maximum},
                  {"description", description}});
}

Json Merge() {
  return Restart({{"type", "string"},
                  {"enum", {"htp", "ltp"}},
                  {"description",
                   "How sources of equal priority on one universe merge: "
                   "htp (highest value per channel) or ltp (latest write)."}});
}

Json LossActionSchema() {
  return Restart({{"type", "string"},
                  {"enum", {"hold", "release"}},
                  {"description",
                   "What a universe does when its last source is lost: hold "
                   "(keep sending the last levels) or release (stop)."}});
}

// The channel range tables of an output's universes (D-23).
Json RangesSchema(Universes universes) {
  const Json channel = {{"type", "integer"}, {"minimum", 1}, {"maximum", 512}};
  return Restart(
      {{"type", "object"},
       {"description",
        absl::StrCat("Per universe (", universes.first, "-", universes.last,
                     "), its channel ranges: how each merges (htp, ltp, or "
                     "exclusive: one owner) and what it does when its sources "
                     "are lost (hold, or safe_value: one value per channel). "
                     "Channels outside every range merge by `merge` and "
                     "hold. An exclusive range needs on_loss, and its "
                     "owner's loss locks it until released in "
                     "state.")},
       {"x-error-codes",
        {{"bad_universe", {"key"}},
         {"bad_range", {"first", "last"}},
         {"no_loss_action", {"first", "last"}},
         {"bad_safe_value", {"expected"}},
         {"release_with_exclusive", Json::array()}}},
       {"maxProperties", 4096},
       {"additionalProperties",
        {{"type", "array"},
         {"maxItems", 512},  // a range per channel at most
         {"items",
          {{"type", "object"},
           {"additionalProperties", false},
           {"required", {"first", "last", "merge"}},
           {"properties",
            {{"first", channel},
             {"last", channel},
             {"merge",
              {{"type", "string"}, {"enum", {"htp", "ltp", "exclusive"}}}},
             {"on_loss",
              {{"type", "string"}, {"enum", {"hold", "safe_value"}}}},
             {"safe_value",
              {{"type", "array"},
               {"maxItems", 512},
               {"items",
                {{"type", "integer"},
                 {"minimum", 0},
                 {"maximum", 255}}}}}}}}}}}});
}

// Rules of a range table node the schema cannot express (F-29); `at` is
// the path of `ranges`.
void CheckRanges(const Json& ranges, std::string_view at, Universes universes,
                 bool release, std::vector<ValueError>& errors) {
  for (const auto& [key, table] : ranges.items()) {
    const std::string path =
        absl::StrCat(at, config::FormatPointer(std::vector<std::string>{key}));
    int universe = -1;
    if (!absl::SimpleAtoi(key, &universe) || universe < universes.first ||
        universe > universes.last || absl::StrCat(universe) != key) {
      errors.push_back(
          {.path = path,
           .code = "bad_universe",
           .message = absl::StrCat("\"", key, "\" is not a universe ",
                                   universes.first, "-", universes.last),
           .params = {{"key", key}}});
      continue;
    }
    std::vector<std::pair<int, int>> spans;
    for (size_t i = 0; i < table.size(); ++i) {
      const Json& range = table[i];
      const int first = range["first"].get<int>();
      const int last = range["last"].get<int>();
      const std::string at_range = absl::StrCat(path, "/", i);
      const Json params = {{"first", first}, {"last", last}};
      const bool overlaps = std::ranges::any_of(spans, [&](const auto& span) {
        return first <= span.second && span.first <= last;
      });
      if (first > last || overlaps) {
        errors.push_back(
            {.path = at_range,
             .code = "bad_range",
             .message = absl::StrCat(
                 first, "-", last,
                 first > last ? " is empty" : " overlaps another range"),
             .params = params});
      }
      spans.emplace_back(first, last);
      const bool exclusive = range["merge"] == "exclusive";
      if (exclusive && !range.contains("on_loss")) {
        errors.push_back(
            {.path = at_range,
             .code = "no_loss_action",
             .message = absl::StrCat("exclusive range ", first, "-", last,
                                     " needs on_loss (F-29)"),
             .params = params});
      }
      if (exclusive && release) {
        errors.push_back({.path = at_range,
                          .code = "release_with_exclusive",
                          .message = "loss_action release cannot apply to "
                                     "an exclusive range: it holds its loss "
                                     "action until released",
                          .params = Json::object()});
      }
      const size_t expected =
          range.value("on_loss", "hold") == "safe_value" && first <= last
              ? static_cast<size_t>(last - first + 1)
              : 0;
      const size_t given = range.value("safe_value", Json::array()).size();
      if (given != expected) {
        errors.push_back({.path = absl::StrCat(at_range, "/safe_value"),
                          .code = "bad_safe_value",
                          .message = absl::StrCat("needs ", expected,
                                                  " values, has ", given),
                          .params = {{"expected", expected}}});
      }
    }
  }
}

// The checks of an output node that has `ranges` and `loss_action`.
std::function<std::vector<ValueError>(const Json&)> CheckOutput(
    std::string path, Universes universes) {
  return [path = std::move(path), universes](const Json& output) {
    std::vector<ValueError> errors;
    CheckRanges(output["ranges"], absl::StrCat(path, "/ranges"), universes,
                output["loss_action"] == "release", errors);
    return errors;
  };
}

RangeTables ToRanges(const Json& ranges) {
  RangeTables tables;
  for (const auto& [key, table] : ranges.items()) {
    int universe = 0;  // checked: a number
    if (!absl::SimpleAtoi(key, &universe)) continue;
    RangeTable& out = tables[static_cast<uint16_t>(universe)];
    for (const Json& range : table) {
      const std::string merge = range["merge"].get<std::string>();
      out.push_back(
          {.first = range["first"].get<uint16_t>(),
           .last = range["last"].get<uint16_t>(),
           .merge = merge == "exclusive" ? ChannelRange::Merge::kExclusive
                    : merge == "ltp"     ? ChannelRange::Merge::kLtp
                                         : ChannelRange::Merge::kHtp,
           .on_loss = range.value("on_loss", "hold") == "safe_value"
                          ? RangeLoss::kSafeValue
                          : RangeLoss::kHold,
           .safe_value = range.value("safe_value", std::vector<uint8_t>{})});
    }
  }
  return tables;
}

// The RDMnet Broker of `text`; none for "".
absl::StatusOr<std::optional<rdmnet::BrokerHost>> ReadBroker(
    std::string_view text) {
  if (text.empty()) return std::nullopt;
  const absl::StatusOr<HostPort> host = ParseHostPort(text);
  if (!host.ok()) return host.status();
  if (IsIpv6(host->host)) {  // rdmnet::BrokerAddress is IPv4
    return absl::InvalidArgumentError(
        "RDMnet reaches a Broker over IPv4 only: a.b.c.d:<port> or "
        "<name>:<port>");
  }
  return rdmnet::BrokerHost{.host = host->host, .port = host->port};
}

// Rules of /outputs/wsc the schema cannot express.
std::vector<ValueError> CheckWsc(const Json& subtree) {
  std::vector<ValueError> errors;
  const auto check = [&errors](std::string path, const std::string& value,
                               std::string_view address) {
    if (const absl::Status status = ParseHostPort(address).status();
        !status.ok()) {
      errors.push_back({.path = std::move(path),
                        .code = "bad_address",
                        .message = std::string(status.message()),
                        .params = {{"value", value}}});
    }
  };
  const std::string next = subtree["next"].get<std::string>();
  if (std::string_view address = next; absl::ConsumePrefix(&address, "ws://")) {
    check("/outputs/wsc/next", next, address);
  }
  const Json& peers = subtree["peers"];
  for (size_t i = 0; i < peers.size(); ++i) {
    const std::string peer = peers[i].get<std::string>();
    check(absl::StrCat("/outputs/wsc/peers/", i), peer, peer);
  }
  return errors;
}

// Rules of /inputs/sacn the schema cannot express.
std::vector<ValueError> CheckSacnInput(const Json& subtree) {
  std::vector<ValueError> errors;
  const Json& routes = subtree["routes"];
  for (size_t i = 0; i < routes.size(); ++i) {
    const std::string text = routes[i].get<std::string>();
    const absl::Status route = ParseSacnInputRoute(text).status();
    if (route.ok()) continue;
    errors.push_back({.path = absl::StrCat("/inputs/sacn/routes/", i),
                      .code = "bad_route",
                      .message = std::string(route.message()),
                      .params = {{"value", text}}});
  }
  const std::string interface = subtree["interface"].get<std::string>();
  if (!interface.empty() && !ParseIpv4(interface)) {
    errors.push_back(
        {.path = "/inputs/sacn/interface",
         .code = "bad_address",
         .message = absl::StrCat("\"", interface, "\" is not a.b.c.d"),
         .params = {{"value", interface}}});
  }
  return errors;
}

std::vector<ValueError> CheckRdm(const Json& subtree) {
  const std::string scope = subtree["rdmnet_scope"].get<std::string>();
  const std::string broker = subtree["rdmnet_broker"].get<std::string>();
  std::vector<ValueError> errors;
  // The schema counts characters, RDMnet bytes.
  if (scope.size() > 62) {
    errors.push_back({.path = "/outputs/rdm/rdmnet_scope",
                      .code = "maxLength",
                      .message = "a scope has at most 62 bytes",
                      .params = {{"value", scope}}});
  }
  if (const auto host = ReadBroker(broker); !host.ok()) {
    errors.push_back({.path = "/outputs/rdm/rdmnet_broker",
                      .code = "bad_address",
                      .message = std::string(host.status().message()),
                      .params = {{"value", broker}}});
  }
  return errors;
}

// Rules of /usb_dmx/devices the schema cannot express.
std::vector<ValueError> CheckUsbDmxDevices(const Json& devices) {
  std::vector<ValueError> errors;
  for (const auto& [key, device] : devices.items()) {
    if (key.empty() || key == "@") {
      errors.push_back(
          {.path = absl::StrCat(
               "/usb_dmx/devices",
               config::FormatPointer(std::vector<std::string>{key})),
           .code = "bad_device",
           .message = absl::StrCat("\"", key,
                                   "\" names no device: give a serial "
                                   "number or @<USB socket>"),
           .params = {{"key", key}}});
    }
  }
  return errors;
}

Json UsbDmxDevicesSchema() {
  Json kinds = {"auto"};
  for (const usb_dmx::WidgetTraits& widget : usb_dmx::AllWidgets()) {
    kinds.push_back(widget.api_name);
  }
  return {
      {"type", "object"},
      {"description",
       "USB DMX devices that play universes, by USB serial number or "
       "@<USB socket> (tools/usb_dmx_list); other devices are listed "
       "but never written to."},
      {"x-restart", true},
      {"x-error-codes", {{"bad_device", {"key"}}}},
      {"maxProperties", 64},
      {"additionalProperties",
       Object(
           {{"kind",
             {{"type", "string"},
              {"enum", std::move(kinds)},
              {"description", "The widget's kind; auto: the detected one."}}},
            {"universes",
             {{"type", "array"},
              {"maxItems", 32},  // more outputs than any widget has
              {"items",
               {{"type", "integer"}, {"minimum", 0}, {"maximum", 65535}}},
              {"description", "Output n plays universes[n]."}}},
            {"rdm",
             {{"type", "boolean"},
              {"default", true},
              {"description",
               "Use RDM on the outputs when /outputs/rdm/enabled is set and "
               "the widget can."}}},
            {"rdm_timeout_ms",
             {{"type", "integer"},
              {"minimum", 5},
              {"maximum", 1000},
              {"default", 100},
              {"description",
               "Milliseconds the widget may take to answer an RDM question; "
               "DMX pauses as long on each question no device answers."}}}})}};
}

// The ValueErrors of a failed Register, for the command line.
absl::Status Explain(const absl::Status& status) {
  const Json error = config::ErrorDocument(status)["error"];
  std::string text = "rejected command line: ";
  if (!error.contains("details")) return status;
  for (const Json& detail : error["details"]) {
    absl::StrAppend(&text, detail["path"].get<std::string>(), ": ",
                    detail["message"].get<std::string>(), "; ");
  }
  text.resize(text.size() - 2);
  return absl::InvalidArgumentError(text);
}

Arbitration ToArbitration(const Json& merge) {
  return merge == "ltp" ? Arbitration::kPriorityLtp : Arbitration::kPriorityHtp;
}

LossAction ToLossAction(const Json& action) {
  return action == "release" ? LossAction::kRelease : LossAction::kHold;
}

}  // namespace

absl::Status RegisterSettings(config::ConfigStore& store, const Json& flags) {
  const auto flags_at = [&flags](std::string_view path) {
    const Json* subtree = config::Find(flags, *config::ParsePointer(path));
    return subtree != nullptr ? *subtree : Json::object();
  };
  const Settings defaults;
  const std::array<config::ConfigNode, 15> nodes = {{
      {.path = "/server",
       .schema = Object(
           {{"name",
             {{"type", "string"},
              {"minLength", 1},
              {"maxLength", 63},  // a DNS-SD instance name (F-03, F-60)
              {"description",
               "Display name of the server; clients identify servers by "
               "ID, not by name."}}},
            {"max_event_streams",
             RestartsApi(
                 {{"type", "integer"},
                  {"minimum", 0},
                  {"maximum", 64},
                  {"description",
                   "How many clients may follow the change stream "
                   "/api/v1/events at once; each holds one API thread."}})},
            {"interfaces",
             {{"type", "array"},
              {"maxItems", 64},
              {"items",
               {{"type", "string"}, {"minLength", 1}, {"maxLength", 255}}},
              {"description",
               "Names of the network interfaces to use for the outputs "
               "(/info/interfaces lists them); empty: all. Applies within "
               "seconds, without a restart."}}},
            {"port", Port("Port of the WebSocket endpoint ws://host:port/ws; "
                          "0: any free port.")},
            {"api_port",
             RestartsApi(Port("Port of the JSON API; 0: any free port."))},
            {"bind_address",
             RestartsApi({{"type", "string"},
                          {"maxLength", 45},
                          {"description",
                           "Address to listen on; empty: all interfaces."}})}}),
       .defaults = {{"name", HostName()},
                    {"max_event_streams", defaults.max_event_streams},
                    {"interfaces", Json::array()},
                    {"port", defaults.port},
                    {"api_port", defaults.api_port},
                    {"bind_address", ""}},
       .check = nullptr,
       .apply = nullptr},
      {.path = "/outputs/sacn",
       .schema = Object({{"merge", Merge()},
                         {"loss_action", LossActionSchema()},
                         {"ranges", RangesSchema(kSacnUniverses)}}),
       .defaults = {{"merge", "htp"},
                    {"loss_action", "hold"},
                    {"ranges", Json::object()}},
       .check = CheckOutput("/outputs/sacn", kSacnUniverses),
       .apply = nullptr},
      {.path = "/outputs/artnet",
       .schema = Object(
           {{"enabled",
             Restart({{"type", "boolean"},
                      {"description",
                       "Send Art-Net; off, a next hop (/outputs/wsc/next) "
                       "gets it instead."}})},
            {"merge", Merge()},
            {"loss_action", LossActionSchema()},
            {"ranges", RangesSchema(kPortAddresses)},
            {"sync", Restart({{"type", "boolean"},
                              {"description",
                               "Broadcast an ArtSync after each round of "
                               "ArtDmx."}})},
            {"strict",
             Restart({{"type", "boolean"},
                      {"description",
                       "Follow Art-Net 4 to the letter instead of doing as "
                       "QLC+ does (D-38)."}})},
            {"poll_ms",
             Count(1000, 10000,
                   "Milliseconds between two ArtPolls, which ask the nodes "
                   "who they are. Art-Net 4 asks for 2500 to 3000. A node "
                   "that is silent for two of them and half a second is "
                   "gone.")}}),
       .defaults = {{"enabled", true},
                    {"merge", "htp"},
                    {"loss_action", "hold"},
                    {"ranges", Json::object()},
                    {"sync", false},
                    {"strict", false},
                    {"poll_ms", defaults.artnet_poll_ms}},
       .check = CheckOutput("/outputs/artnet", kPortAddresses),
       .apply = nullptr},
      {.path = "/outputs/wsc",
       .schema = WithErrorCodes(
           Object(
               {{"next",
                 Restart({{"type", "string"},
                          {"pattern", "^(ws://[^/?#]+)?$"},
                          {"maxLength", 270},
                          {"description",
                           "The next hop, ws://<host>:<port>: the server that "
                           "gets what this one cannot output (DECISIONS.org "
                           "D-46); empty: none."}})},
                {"peers",
                 Restart(
                     {{"type", "array"},
                      {"items",
                       {{"type", "string"},
                        {"pattern",
                         R"(^([^:/?#\[\]]+|\[[0-9A-Fa-f:.]+\]):[0-9]{1,5}$)"},
                        {"maxLength", 260}}},
                      {"maxItems", 64},
                      {"description",
                       "The JSON APIs, <host>:<port> or [<IPv6>]:<port>, of "
                       "other servers that "
                       "are peers besides those that mDNS finds (D-46)."}})},
                {"find_peers",
                 Restart({{"type", "boolean"},
                          {"description",
                           "Find the other servers on the network by mDNS, as "
                           "peers (D-46)."}})}}),
           {{"bad_address", {"value"}}}),
       .defaults = {{"next", ""},
                    {"peers", Json::array()},
                    {"find_peers", true}},
       .check = CheckWsc,
       .apply = nullptr},
      {.path = "/inputs/sacn",
       .schema =
           [] {
             Json schema = Object(
                 {{"routes",
                   Restart({{"type", "array"},
                            {"maxItems", 1024},
                            {"items", {{"type", "string"}, {"maxLength", 64}}},
                            {"description",
                             "<in>:<output>/<out> sends input universe <in> on "
                             "as universe <out> of an output: sacn (the "
                             "default: <in>:<out>), artnet or dmx512 (USB DMX "
                             "ports). sacn is sent multicast and artnet to "
                             "every node, or both unicast with "
                             "@a.b.c.d[:port] at the end."}})},
                  {"interface",
                   Restart({{"type", "string"},
                            {"maxLength", 15},
                            {"description",
                             "IPv4 address of the interface that joins the "
                             "multicast groups; empty: chosen by the OS."}})}});
             schema["x-error-codes"] = {{"bad_route", {"value"}},
                                        {"bad_address", {"value"}}};
             return schema;
           }(),
       .defaults = {{"routes", Json::array()}, {"interface", ""}},
       .check = CheckSacnInput,
       .apply = nullptr},
      {.path = "/usb_dmx/devices",
       .schema = UsbDmxDevicesSchema(),
       .defaults = Json::object(),
       .check = [](const Json& devices) { return CheckUsbDmxDevices(devices); },
       .apply = nullptr},
      {.path = "/outputs/dmx512",
       .schema = Object({{"ranges", RangesSchema(kWscUniverses)}}),
       .defaults = {{"ranges", Json::object()}},
       .check =
           [](const Json& output) {
             std::vector<ValueError> errors;
             CheckRanges(output["ranges"], "/outputs/dmx512/ranges",
                         kWscUniverses, false, errors);
             return errors;
           },
       .apply = nullptr},
      {.path = "/outputs/osc",
       .schema = Object({{"map", Restart(OscMapSchema())}}),
       .defaults = {{"map", Json::array()}},
       .check =
           [](const Json& output) {
             std::vector<ValueError> errors;
             ReadOscMap(output["map"], "/outputs/osc/map", errors);
             return errors;
           },
       .apply = nullptr},
      {.path = "/outputs/midi",
       .schema = Object({{"ports", Restart(MidiPortsSchema(
                                       "The MIDI outputs by the number that "
                                       "consoles use for them (port_index, "
                                       "0-255)."))},
                         {"map", Restart(MidiMapSchema())}}),
       .defaults = {{"ports", Json::object()}, {"map", Json::array()}},
       .check =
           [](const Json& output) {
             std::vector<ValueError> errors;
             ReadMidiPorts(output["ports"], "/outputs/midi/ports", errors);
             ReadMidiMap(output["map"], "/outputs/midi/map", errors);
             return errors;
           },
       .apply = nullptr},
      {.path = "/outputs/rdm",
       .schema = WithErrorCodes(
           Object(
               {{"enabled",
                 Restart(
                     {{"type", "boolean"},
                      {"description",
                       "Find RDM devices through Art-Net gateways, USB DMX "
                       "devices "
                       "and the RDMnet Broker, and let consoles read and set "
                       "their parameters."}})},
                {"exclude",
                 Restart(
                     {{"type", "array"},
                      {"maxItems", kPortAddresses.last + 1},
                      {"items",
                       {{"type", "integer"},
                        {"minimum", kPortAddresses.first},
                        {"maximum", kPortAddresses.last}}},
                      {"description",
                       "Art-Net Port-Addresses (0-32767) without RDM, for "
                       "lines whose devices misbehave when they get it."}})},
                {"rdmnet_scope",
                 Restart({{"type", "string"},
                          {"minLength", 1},
                          {"maxLength", 62},
                          {"description",
                           "The scope whose RDMnet Broker the server uses."}})},
                {"rdmnet_broker",
                 Restart({{"type", "string"},
                          {"maxLength", 270},
                          {"description",
                           "The RDMnet Broker as <host>:<port>; empty: the one "
                           "that the network announces for the scope."}})}}),
           {{"bad_address", {"value"}}}),
       .defaults = {{"enabled", false},
                    {"exclude", Json::array()},
                    {"rdmnet_scope", "default"},
                    {"rdmnet_broker", ""}},
       .check = CheckRdm,
       .apply = nullptr},
      {.path = "/inputs/midi",
       .schema = Object(
           {{"ports",
             Restart(MidiPortsSchema(
                 "The MIDI inputs whose messages go to the consoles as "
                 "feedback, by number (0-255); give a device the number of "
                 "its output."))}}),
       .defaults = {{"ports", Json::object()}},
       .check =
           [](const Json& input) {
             std::vector<ValueError> errors;
             ReadMidiPorts(input["ports"], "/inputs/midi/ports", errors);
             return errors;
           },
       .apply = nullptr},
      {.path = "/inputs/osc",
       .schema = Object(
           {{"port", Restart(Port("UDP port for OSC messages, which go to "
                                  "the consoles as feedback; 0: none."))}}),
       .defaults = {{"port", 0}},
       .check = nullptr,
       .apply = nullptr},
      {.path = "/discovery",
       .schema = Object(
           {{"enabled",
             Restart({{"type", "boolean"},
                      {"description",
                       "Look for the devices behind the server: ask Art-Net "
                       "nodes all the time and not only while Art-Net is "
                       "sent, listen for sACN sources, browse for OSC "
                       "devices, and ask MIDI devices who they are. RDM has "
                       "its own switch, /outputs/rdm/enabled."}})},
            {"osc_refresh_s",
             Count(5, 86400,
                   "Seconds after which an OSCQuery device is asked again for "
                   "its methods.")},
            {"osc_timeout_ms",
             Count(100, 30000,
                   "Milliseconds that an OSCQuery device has to take the "
                   "connection, and again for each of its two answers. A "
                   "restart of the server may wait as long.")}}),
       .defaults = {{"enabled", defaults.discovery_enabled},
                    {"osc_refresh_s", defaults.osc_refresh_s},
                    {"osc_timeout_ms", defaults.osc_timeout_ms}},
       .check = nullptr,
       .apply = nullptr},
      {.path = "/limits",
       .schema = Object(
           {{"connections",
             Count(1, 4096,
                   "WebSockets and WebRTC peer connections at once; one more "
                   "is closed.")},
            {"idle_s",
             Count(1, 3600,
                   "Seconds after which a connection that has started no "
                   "WSC session is closed.")},
            {"next_hop_silence_s",
             Count(1, 600,
                   "Seconds the next hop may stay silent, not even answering "
                   "keepalives, before the link to it is closed and opened "
                   "again.")},
            {"osc_path_bytes",
             Count(16, 8192,
                   "Bytes of the longest OSC path the OSC input takes; each "
                   "path is kept per console as feedback.")},
            {"streams", Count(1, 65536,
                              "Streams (destination and universe) of each of "
                              "the sACN and Art-Net outputs, and parameters "
                              "of the OSC output, at once; one more "
                              "is refused with CONFIG_ERROR.")},
            {"rdm_devices", Count(1, 65536,
                                  "RDM devices the server holds from Art-Net "
                                  "gateways, and from RDMnet gateways; a table "
                                  "that would make more is dropped.")},
            {"stream_counters",
             Count(1, 1048576,
                   "Output streams with counters of their own in "
                   "/info/metrics, kept after the stream ends; further "
                   "streams count together under \"other\".")},
            {"artnet_nodes",
             Count(1, 65536,
                   "Art-Net nodes the server keeps from their ArtPollReply; "
                   "one more is left out until another falls silent.")},
            {"mdns_services",
             Count(1, 4096,
                   "Services each mDNS search keeps: peers, RDMnet "
                   "Brokers and OSC devices; one more is left out until "
                   "another goes.")},
            {"sacn_sources", Count(1, 1024,
                                   "sACN sources of each input universe at "
                                   "once; packets from one more are dropped.")},
            {"sacn_discovered",
             Count(1, 4096,
                   "sACN sources listed from their universe discovery; one "
                   "more is left out until another falls silent.")},
            {"feedback_events",
             Count(1, 65536,
                   "Feedback events that wait for each console that does not "
                   "keep up; further ones are dropped.")},
            {"feedback_params",
             Count(1, 65536,
                   "Feedback parameters whose latest value is kept for each "
                   "console; further ones are dropped.")},
            {"feedback_queue",
             Count(1, 65536,
                   "Feedback messages that wait to be handed to the consoles; "
                   "further ones are dropped.")},
            {"rdmnet_commands",
             Count(1, 65536,
                   "RDM commands sent through RDMnet that wait for an answer; "
                   "past that, the oldest is forgotten.")}}),
       .defaults = {{"connections", defaults.limits.connections},
                    {"idle_s", defaults.limits.idle_s},
                    {"next_hop_silence_s", defaults.limits.next_hop_silence_s},
                    {"osc_path_bytes", defaults.limits.osc_path_bytes},
                    {"streams", defaults.limits.streams},
                    {"rdm_devices", defaults.limits.rdm_devices},
                    {"stream_counters", defaults.limits.stream_counters},
                    {"artnet_nodes", defaults.limits.artnet_nodes},
                    {"mdns_services", defaults.limits.mdns_services},
                    {"sacn_sources", defaults.limits.sacn_sources},
                    {"sacn_discovered", defaults.limits.sacn_discovered},
                    {"feedback_events", defaults.limits.feedback_events},
                    {"feedback_params", defaults.limits.feedback_params},
                    {"feedback_queue", defaults.limits.feedback_queue},
                    {"rdmnet_commands", defaults.limits.rdmnet_commands}},
       .check = nullptr,
       .apply = nullptr},
      {.path = "/feedback",
       .schema = Object({{"routes", Restart(FeedbackRoutesSchema())}}),
       .defaults = {{"routes", Json::array()}},
       .check =
           [](const Json& feedback) {
             std::vector<ValueError> errors;
             ReadFeedbackRoutes(feedback["routes"], "/feedback/routes", errors);
             return errors;
           },
       .apply = nullptr},
  }};
  for (const config::ConfigNode& node : nodes) {
    if (absl::Status status = store.Register(node, flags_at(node.path));
        !status.ok()) {
      return Explain(status);
    }
  }
  return absl::OkStatus();
}

absl::StatusOr<Settings> ReadSettings(const Json& cfg) {
  const Json& server = cfg["server"];
  const Json& sacn = cfg["outputs"]["sacn"];
  const Json& artnet = cfg["outputs"]["artnet"];
  const Json& input = cfg["inputs"]["sacn"];
  Settings settings{
      .port = server["port"].get<uint16_t>(),
      .api_port = server["api_port"].get<uint16_t>(),
      .bind_address = server["bind_address"].get<std::string>(),
      .max_event_streams = server["max_event_streams"].get<int>(),
      .sacn_arbitration = ToArbitration(sacn["merge"]),
      .sacn_loss_action = ToLossAction(sacn["loss_action"]),
      .sacn_ranges = ToRanges(sacn["ranges"]),
      .artnet_ranges = ToRanges(artnet["ranges"]),
      .dmx512_ranges = ToRanges(cfg["outputs"]["dmx512"]["ranges"]),
      .osc_map = {},
      .midi_ports = {},
      .midi_map = {},
      .midi_inputs = {},
      .osc_input_port = cfg["inputs"]["osc"]["port"].get<uint16_t>(),
      .feedback_routes = {},
      .artnet_arbitration = ToArbitration(artnet["merge"]),
      .artnet_loss_action = ToLossAction(artnet["loss_action"]),
      .artnet_enabled = artnet["enabled"].get<bool>(),
      .artnet_sync = artnet["sync"].get<bool>(),
      .artnet_strict = artnet["strict"].get<bool>(),
      .artnet_poll_ms = artnet["poll_ms"].get<int>(),
      .rdm_enabled = cfg["outputs"]["rdm"]["enabled"].get<bool>(),
      .rdm_excluded =
          cfg["outputs"]["rdm"]["exclude"].get<std::set<uint16_t>>(),
      .rdmnet_scope = cfg["outputs"]["rdm"]["rdmnet_scope"].get<std::string>(),
      .sacn_input = {},
      .sacn_input_interface = {},
      .usb_dmx = {},
      .wsc_next = cfg["outputs"]["wsc"]["next"].get<std::string>(),
      .wsc_peers =
          cfg["outputs"]["wsc"]["peers"].get<std::vector<std::string>>(),
      .wsc_find_peers = cfg["outputs"]["wsc"]["find_peers"].get<bool>(),
      .discovery_enabled = cfg["discovery"]["enabled"].get<bool>(),
      .osc_refresh_s = cfg["discovery"]["osc_refresh_s"].get<int>(),
      .osc_timeout_ms = cfg["discovery"]["osc_timeout_ms"].get<int>(),
      .limits = {.connections = cfg["limits"]["connections"].get<int>(),
                 .idle_s = cfg["limits"]["idle_s"].get<int>(),
                 .next_hop_silence_s =
                     cfg["limits"]["next_hop_silence_s"].get<int>(),
                 .osc_path_bytes = cfg["limits"]["osc_path_bytes"].get<int>(),
                 .streams = cfg["limits"]["streams"].get<int>(),
                 .rdm_devices = cfg["limits"]["rdm_devices"].get<int>(),
                 .stream_counters = cfg["limits"]["stream_counters"].get<int>(),
                 .artnet_nodes = cfg["limits"]["artnet_nodes"].get<int>(),
                 .mdns_services = cfg["limits"]["mdns_services"].get<int>(),
                 .sacn_sources = cfg["limits"]["sacn_sources"].get<int>(),
                 .sacn_discovered = cfg["limits"]["sacn_discovered"].get<int>(),
                 .feedback_events = cfg["limits"]["feedback_events"].get<int>(),
                 .feedback_params = cfg["limits"]["feedback_params"].get<int>(),
                 .feedback_queue = cfg["limits"]["feedback_queue"].get<int>(),
                 .rdmnet_commands =
                     cfg["limits"]["rdmnet_commands"].get<int>()},
  };
  absl::StatusOr<std::optional<rdmnet::BrokerHost>> broker =
      ReadBroker(cfg["outputs"]["rdm"]["rdmnet_broker"].get<std::string>());
  if (!broker.ok()) return broker.status();
  settings.rdmnet_broker = *std::move(broker);
  for (const auto& [key, device] : cfg["usb_dmx"]["devices"].items()) {
    const std::string kind = device.value("kind", "auto");
    settings.usb_dmx.devices.push_back(
        {.device = key,
         .kind = kind == "auto" ? std::nullopt : usb_dmx::ParseWidgetKind(kind),
         .universes = device.value("universes", std::vector<uint16_t>{}),
         .rdm = device.value("rdm", true),
         .rdm_timeout =
             std::chrono::milliseconds(device.value("rdm_timeout_ms", 100))});
  }
  // The nodes' checks passed: these parse.
  std::vector<ValueError> errors;
  settings.osc_map =
      ReadOscMap(cfg["outputs"]["osc"]["map"], "/outputs/osc/map", errors);
  const Json& midi = cfg["outputs"]["midi"];
  settings.midi_ports =
      ReadMidiPorts(midi["ports"], "/outputs/midi/ports", errors);
  settings.midi_map = ReadMidiMap(midi["map"], "/outputs/midi/map", errors);
  settings.midi_inputs = ReadMidiPorts(cfg["inputs"]["midi"]["ports"],
                                       "/inputs/midi/ports", errors);
  settings.feedback_routes =
      ReadFeedbackRoutes(cfg["feedback"]["routes"], "/feedback/routes", errors);
  if (!errors.empty()) return config::ValidationFailed(errors);
  for (const Json& route : input["routes"]) {
    absl::StatusOr<SacnInputRoute> parsed =
        ParseSacnInputRoute(route.get<std::string>());
    if (!parsed.ok()) return parsed.status();
    settings.sacn_input.push_back(*parsed);
  }
  // The node's check passed: empty, or an address.
  settings.sacn_input_interface =
      ParseIpv4(input["interface"].get<std::string>())
          .value_or(std::array<uint8_t, 4>{});
  return settings;
}

}  // namespace wsc_server

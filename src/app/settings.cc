#include "src/app/settings.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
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

// The channel range tables of an output's universes (D-23); `outside` says
// how the channels outside every range merge.
Json RangesSchema(Universes universes,
                  std::string_view outside = "as `merge` says") {
  const auto channel = [](std::string_view description) -> Json {
    return {{"type", "integer"},
            {"minimum", 1},
            {"maximum", 512},
            {"description", description}};
  };
  return Restart(
      {{"type", "object"},
       {"description",
        absl::StrCat("Per universe (", universes.first, "-", universes.last,
                     "), its channel ranges: how each merges (htp, ltp, or "
                     "exclusive: one owner) and what it does when its sources "
                     "are lost (hold, or safe_value: one value per channel). "
                     "Channels outside every range merge ",
                     outside,
                     " and hold. An exclusive range needs on_loss, and its "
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
         {"description", "The channel ranges of the universe."},
         {"items",
          {{"type", "object"},
           {"additionalProperties", false},
           {"required", {"first", "last", "merge"}},
           {"properties",
            {{"first", channel("The first channel of the range.")},
             {"last", channel("The last channel of the range.")},
             {"merge",
              {{"type", "string"},
               {"enum", {"htp", "ltp", "exclusive"}},
               {"description",
                "How sources of equal priority merge: htp (highest value), ltp "
                "(latest write) or exclusive (one owner)."}}},
             {"on_loss",
              {{"type", "string"},
               {"enum", {"hold", "safe_value"}},
               {"description",
                "What happens when the sources are lost: hold (keep the last "
                "levels) or safe_value (send the safe values)."}}},
             {"safe_value",
              {{"type", "array"},
               {"maxItems", 512},
               {"description",
                "The levels sent when the sources are lost, one per channel."},
               {"items",
                {{"type", "integer"},
                 {"minimum", 0},
                 {"maximum", 255},
                 {"description", "The level of a channel."}}}}}}}}}}}});
}

// The numbers of an output's universes on the network (D-53).
Json SendAsSchema(Universes universes) {
  return Restart(
      {{"type", "object"},
       {"description",
        "Per universe of the consoles, the number under which it is sent, for "
        "devices whose numbers cannot be changed. What is left out keeps its "
        "number. A universe whose number another one has is not sent. All "
        "other settings go by the universe of the consoles."},
       {"x-error-codes",
        {{"bad_universe", {"key"}}, {"same_number", {"number", "universe"}}}},
       {"maxProperties", 4096},
       {"additionalProperties",
        {{"type", "integer"},
         {"minimum", universes.first},
         {"maximum", universes.last},
         {"description", "The universe that the devices get."}}}});
}

// Whether `key`, at `path`, is one of the universes; an error if not.
bool CheckUniverse(const std::string& key, const std::string& path,
                   Universes universes, std::vector<ValueError>& errors) {
  int universe = -1;
  if (absl::SimpleAtoi(key, &universe) && universe >= universes.first &&
      universe <= universes.last && absl::StrCat(universe) == key) {
    return true;
  }
  errors.push_back(
      {.path = path,
       .code = "bad_universe",
       .message = absl::StrCat("\"", key, "\" is not a universe ",
                               universes.first, "-", universes.last),
       .params = {{"key", key}}});
  return false;
}

// Rules of a range table node the schema cannot express (F-29); `at` is
// the path of `ranges`.
void CheckRanges(const Json& ranges, std::string_view at, Universes universes,
                 bool release, std::vector<ValueError>& errors) {
  for (const auto& [key, table] : ranges.items()) {
    const std::string path =
        absl::StrCat(at, config::FormatPointer(std::vector<std::string>{key}));
    if (!CheckUniverse(key, path, universes, errors)) continue;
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

// Repeats faster than the maximum would break it; 0 is no maximum.
void CheckRates(int min, int max, std::string path,
                std::vector<ValueError>& errors) {
  if (min <= max || max == 0) return;
  errors.push_back(
      {.path = std::move(path),
       .code = "min_above_max",
       .message = absl::StrCat("min_rate ", min, " is above max_rate ", max),
       .params = {{"min", min}, {"max", max}}});
}

// Rules of a universe map that the schema cannot express; `at` is its path.
void CheckSendAs(const Json& send_as, std::string_view at, Universes universes,
                 std::vector<ValueError>& errors) {
  std::map<int, std::string> senders;  // by number
  for (const auto& [key, number] : send_as.items()) {
    const std::string path =
        absl::StrCat(at, config::FormatPointer(std::vector<std::string>{key}));
    if (!CheckUniverse(key, path, universes, errors)) continue;
    const auto [other, first] = senders.try_emplace(number.get<int>(), key);
    if (first) continue;
    errors.push_back(
        {.path = path,
         .code = "same_number",
         .message = absl::StrCat("universe ", other->second, " is sent as ",
                                 other->first, " already"),
         .params = {{"number", other->first}, {"universe", other->second}}});
  }
}

// The checks of a DMX-family output's node; DMX512 has no `loss_action` and
// no `send_as`.
std::function<std::vector<ValueError>(const Json&)> CheckOutput(
    std::string path, Universes universes) {
  return [path = std::move(path), universes](const Json& output) {
    std::vector<ValueError> errors;
    CheckRanges(output["ranges"], absl::StrCat(path, "/ranges"), universes,
                output.value("loss_action", "hold") == "release", errors);
    CheckSendAs(output.value("send_as", Json::object()),
                absl::StrCat(path, "/send_as"), universes, errors);
    const int min = output["min_rate"].get<int>();
    const int max = output["max_rate"].get<int>();
    CheckRates(min, max, absl::StrCat(path, "/min_rate"), errors);
    for (const auto& [key, own] : output["universes"].items()) {
      const std::string at =
          absl::StrCat(path, "/universes",
                       config::FormatPointer(std::vector<std::string>{key}));
      if (!CheckUniverse(key, at, universes, errors)) continue;
      CheckRates(own.value("min_rate", min), own.value("max_rate", max), at,
                 errors);
    }
    return errors;
  };
}

// The checks of an event output's node; only OSC has `targets`.
std::function<std::vector<ValueError>(const Json&)> CheckEventOutput(
    std::string path) {
  return [path = std::move(path)](const Json& output) {
    std::vector<ValueError> errors;
    CheckRates(output["min_rate"].get<int>(), output["max_rate"].get<int>(),
               absl::StrCat(path, "/min_rate"), errors);
    if (output.contains("targets")) {
      CheckOscTargets(output["targets"], absl::StrCat(path, "/targets"),
                      errors);
    }
    return errors;
  };
}

UniverseMap ToUniverseMap(const Json& send_as) {
  std::map<uint16_t, uint16_t> numbers;
  for (const auto& [key, number] : send_as.items()) {
    int universe = 0;  // checked: a number
    if (!absl::SimpleAtoi(key, &universe)) continue;
    numbers[static_cast<uint16_t>(universe)] = number.get<uint16_t>();
  }
  return UniverseMap(numbers);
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
absl::StatusOr<std::optional<rdmnet::BrokerHost>> ParseBroker(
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

std::optional<rdmnet::BrokerHost> ReadBroker(const Json& value,
                                             std::string_view path,
                                             std::vector<ValueError>& errors) {
  auto broker = ParseBroker(value.get<std::string>());
  if (broker.ok()) return *std::move(broker);
  errors.push_back({.path = std::string(path),
                    .code = "bad_address",
                    .message = std::string(broker.status().message()),
                    .params = {{"value", value}}});
  return std::nullopt;
}

std::string ReadBindAddress(const Json& value, std::string_view path,
                            std::vector<ValueError>& errors) {
  std::string address = value.get<std::string>();
  if (!address.empty() && address != "localhost" && !ParseIpv4(address) &&
      !ParseIpv6(address)) {
    errors.push_back(
        {.path = std::string(path),
         .code = "bad_address",
         .message = absl::StrCat("\"", address,
                                 "\" is not an IP address or localhost"),
         .params = {{"value", value}}});
  }
  return address;
}

std::string ReadScope(const Json& value, std::string_view path,
                      std::vector<ValueError>& errors) {
  std::string scope = value.get<std::string>();
  // The schema counts characters, RDMnet bytes.
  if (scope.size() > 62) {
    errors.push_back({.path = std::string(path),
                      .code = "maxLength",
                      .message = "a scope has at most 62 bytes",
                      .params = {{"value", scope}}});
  }
  return scope;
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

std::vector<SacnInputRoute> ReadSacnRoutes(const Json& value,
                                           std::string_view path,
                                           std::vector<ValueError>& errors) {
  std::vector<SacnInputRoute> routes;
  for (size_t i = 0; i < value.size(); ++i) {
    const std::string text = value[i].get<std::string>();
    absl::StatusOr<SacnInputRoute> route = ParseSacnInputRoute(text);
    if (route.ok()) {
      routes.push_back(*std::move(route));
      continue;
    }
    errors.push_back({.path = absl::StrCat(path, "/", i),
                      .code = "bad_route",
                      .message = std::string(route.status().message()),
                      .params = {{"value", text}}});
  }
  return routes;
}

usb_dmx::UsbDmxConfig ReadUsbDmxDevices(const Json& value,
                                        std::string_view path,
                                        std::vector<ValueError>& errors) {
  usb_dmx::UsbDmxConfig config;
  for (const auto& [key, device] : value.items()) {
    if (key.empty() || key == "@") {
      errors.push_back(
          {.path = absl::StrCat(
               path, config::FormatPointer(std::vector<std::string>{key})),
           .code = "bad_device",
           .message = absl::StrCat("\"", key,
                                   "\" names no device: give a serial "
                                   "number or @<USB socket>"),
           .params = {{"key", key}}});
      continue;
    }
    const std::string kind = device.value("kind", "auto");
    config.devices.push_back(
        {.device = key,
         .kind = kind == "auto" ? std::nullopt : usb_dmx::ParseWidgetKind(kind),
         .universes = device.value("universes", std::vector<uint16_t>{}),
         .rdm = device.value("rdm", true),
         .rdm_timeout =
             std::chrono::milliseconds(device.value("rdm_timeout", 100))});
  }
  return config;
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
               {{"type", "integer"},
                {"minimum", 0},
                {"maximum", 65535},
                {"description", "A universe."}}},
              {"description",
               "The universes its outputs play: the first output plays the "
               "first."}}},
            {"rdm",
             {{"type", "boolean"},
              {"default", true},
              {"description",
               "Use RDM on the outputs when /outputs/rdm/enabled is set and "
               "the widget can."}}},
            {"rdm_timeout",
             {{"type", "integer"},
              {"minimum", 5},
              {"maximum", 1000},
              {"default", 100},
              {"x-unit", "ms"},
              {"description",
               "Time the widget may take to answer an RDM question; "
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

// Turns a setting's value, which has passed the schema, into its part of
// Settings; adds what is wrong with it to `errors`, at `path`.
using Reader =
    std::function<void(const Json& value, std::string_view path,
                       Settings& settings, std::vector<ValueError>& errors)>;

// One setting that applies at a restart: everything about it but its field.
struct Setting {
  std::string_view key;  // in its node; empty: the node is the setting
  Json initial;
  Json schema;
  Reader read;
};

struct Node {
  std::string path;
  std::vector<Setting> settings;  // besides those in LiveSettings
  Json error_codes = nullptr;     // x-error-codes
  // Rules that concern several settings.
  std::function<std::vector<ValueError>(const Json& subtree)> check = nullptr;
  std::vector<std::string> retired = {};
};

template <typename T>
Reader Into(T Settings::*field) {
  return [field](const Json& value, std::string_view /*path*/,
                 Settings& settings, std::vector<ValueError>& /*errors*/) {
    settings.*field = value.get<T>();
  };
}

// `convert`(value) gives the field's value.
template <typename T>
Reader Into(T Settings::*field, T (*convert)(const Json&)) {
  return [field, convert](const Json& value, std::string_view /*path*/,
                          Settings& settings,
                          std::vector<ValueError>& /*errors*/) {
    settings.*field = convert(value);
  };
}

// `read`(value, path, errors) gives the field's value and what is wrong.
template <typename T>
Reader Into(T Settings::*field, T (*read)(const Json&, std::string_view,
                                          std::vector<ValueError>&)) {
  return [field, read](const Json& value, std::string_view path,
                       Settings& settings, std::vector<ValueError>& errors) {
    settings.*field = read(value, path, errors);
  };
}

Json Flag(std::string_view description) {
  return Restart({{"type", "boolean"}, {"description", description}});
}

// Every setting that applies at a restart, by node.
std::vector<Node> Nodes() {
  const Settings defaults;
  const Json none = Json::object();
  const Json empty = Json::array();
  const Json rate_errors = {{"min_above_max", {"min", "max"}}};
  return {
      {.path = "/server",
       .settings =
           {{"max_event_streams", defaults.max_event_streams,
             RestartsApi(
                 {{"type", "integer"},
                  {"minimum", 0},
                  {"maximum", 64},
                  {"description",
                   "How many clients may follow the change stream "
                   "/api/v1/events at once; each holds one API thread."}}),
             Into(&Settings::max_event_streams)},
            {"api_hosts", empty,
             RestartsApi(
                 {{"type", "array"},
                  {"maxItems", 16},
                  {"items",
                   {{"type", "string"},
                    {"pattern", R"(^[A-Za-z0-9-]+(\.[A-Za-z0-9-]+)*$)"},
                    {"maxLength", 253},
                    {"description", "A name."}}},
                  {"description",
                   "Names by which clients reach the JSON API, besides IP "
                   "addresses, names without a dot, and names under local, "
                   "lan, internal and home.arpa."}}),
             Into(&Settings::api_hosts)},
            {"port", defaults.port,
             Port("Port of the WebSocket endpoint ws://host:port/ws; "
                  "0: any free port."),
             Into(&Settings::port)},
            {"api_port", defaults.api_port,
             RestartsApi(Port("Port of the JSON API; 0: any free port.")),
             Into(&Settings::api_port)},
            {"bind_address", defaults.bind_address,
             RestartsApi({{"type", "string"},
                          {"maxLength", 45},
                          {"description",
                           "IP address to listen on, or localhost; empty: "
                           "all interfaces."}}),
             Into(&Settings::bind_address, ReadBindAddress)}},
       .error_codes = {{"bad_address", {"value"}}}},
      {.path = "/outputs/sacn",
       .settings = {{"enabled", defaults.sacn_enabled,
                     Flag("Send sACN; off, a next hop (/outputs/wsc/next) "
                          "gets it instead."),
                     Into(&Settings::sacn_enabled)},
                    {"merge", "htp", Merge(),
                     Into(&Settings::sacn_arbitration, ToArbitration)},
                    {"loss_action", "hold", LossActionSchema(),
                     Into(&Settings::sacn_loss_action, ToLossAction)},
                    {"ranges", none, RangesSchema(kSacnUniverses),
                     Into(&Settings::sacn_ranges, ToRanges)},
                    {"send_as", none, SendAsSchema(kSacnUniverses),
                     Into(&Settings::sacn_send_as, ToUniverseMap)}},
       .error_codes = rate_errors,
       .check = CheckOutput("/outputs/sacn", kSacnUniverses)},
      {.path = "/outputs/artnet",
       .settings = {{"enabled", defaults.artnet_enabled,
                     Flag("Send Art-Net, and use RDM through its gateways; "
                          "off, a next hop (/outputs/wsc/next) gets the "
                          "Art-Net instead."),
                     Into(&Settings::artnet_enabled)},
                    {"merge", "htp", Merge(),
                     Into(&Settings::artnet_arbitration, ToArbitration)},
                    {"loss_action", "hold", LossActionSchema(),
                     Into(&Settings::artnet_loss_action, ToLossAction)},
                    {"ranges", none, RangesSchema(kPortAddresses),
                     Into(&Settings::artnet_ranges, ToRanges)},
                    {"send_as", none, SendAsSchema(kPortAddresses),
                     Into(&Settings::artnet_send_as, ToUniverseMap)},
                    {"sync", defaults.artnet_sync,
                     Flag("Broadcast an ArtSync after each round of ArtDmx."),
                     Into(&Settings::artnet_sync)},
                    {"strict", defaults.artnet_strict,
                     Flag("Off: levels that a console sends to no certain "
                          "address are broadcast. Every device on the "
                          "network gets them, also older ones. On: as the "
                          "Art-Net 4 standard asks, they go only to the "
                          "nodes that announce that universe. That is less "
                          "traffic, but a node that does not announce its "
                          "universes gets nothing."),
                     Into(&Settings::artnet_strict)},
                    {"rdm", defaults.artnet_rdm,
                     Flag("Use RDM through the Art-Net gateways when "
                          "/outputs/rdm/enabled is set."),
                     Into(&Settings::artnet_rdm)}},
       .error_codes = rate_errors,
       .check = CheckOutput("/outputs/artnet", kPortAddresses)},
      {.path = "/outputs/wsc",
       .settings =
           {{"next", defaults.wsc_next,
             Restart({{"type", "string"},
                      {"pattern", "^(ws://[^/?#]+)?$"},
                      {"maxLength", 270},
                      {"description",
                       "The next hop, ws://<host>:<port>: the server that "
                       "gets what this one cannot output; empty: none."}}),
             Into(&Settings::wsc_next)},
            {"peers", empty,
             Restart({{"type", "array"},
                      {"items",
                       {{"type", "string"},
                        {"pattern",
                         R"(^([^:/?#\[\]]+|\[[0-9A-Fa-f:.]+\]):[0-9]{1,5}$)"},
                        {"maxLength", 260},
                        {"description", "The address of a JSON API."}}},
                      {"maxItems", 64},
                      {"description",
                       "The JSON APIs, <host>:<port> or [<IPv6>]:<port>, of "
                       "other servers that "
                       "are peers besides those that mDNS finds."}}),
             Into(&Settings::wsc_peers)},
            {"find_peers", defaults.wsc_find_peers,
             Flag("Find the other servers on the network by mDNS, as "
                  "peers."),
             Into(&Settings::wsc_find_peers)}},
       .error_codes = {{"bad_address", {"value"}}},
       .check = CheckWsc},
      {.path = "/inputs/sacn",
       .settings = {{"enabled", defaults.sacn_input_enabled,
                     Flag("Receive sACN for the routes, and look for its "
                          "sources."),
                     Into(&Settings::sacn_input_enabled)},
                    {"routes", empty,
                     Restart({{"type", "array"},
                              {"maxItems", 1024},
                              {"items",
                               {{"type", "string"},
                                {"maxLength", 64},
                                {"description", "A route."}}},
                              {"description",
                               "<in>:<output>/<out> sends input universe <in> "
                               "on as universe <out> of an output: sacn (the "
                               "default: <in>:<out>), artnet or dmx512 (USB "
                               "DMX ports). sacn is sent multicast and artnet "
                               "to every node, or both unicast with "
                               "@a.b.c.d[:port] at the end."}}),
                     Into(&Settings::sacn_input, ReadSacnRoutes)}},
       .error_codes = {{"bad_route", {"value"}}},
       .retired = {"interface"}},
      {.path = "/usb_dmx/devices",
       .settings = {{"", none, UsbDmxDevicesSchema(),
                     Into(&Settings::usb_dmx, ReadUsbDmxDevices)}}},
      {.path = "/outputs/dmx512",
       .settings = {{"ranges", none, RangesSchema(kWscUniverses, "htp"),
                     Into(&Settings::dmx512_ranges, ToRanges)}},
       .error_codes = rate_errors,
       .check = CheckOutput("/outputs/dmx512", kWscUniverses)},
      {.path = "/outputs/osc",
       .settings = {{"map", empty, Restart(OscMapSchema()),
                     Into(&Settings::osc_map, ReadOscMap)}},
       .error_codes = rate_errors,
       .check = CheckEventOutput("/outputs/osc")},
      {.path = "/outputs/midi",
       .settings = {{"ports", none,
                     Restart(
                         MidiPortsSchema("The MIDI outputs by the number that "
                                         "consoles use for them (port_index, "
                                         "0-255).")),
                     Into(&Settings::midi_ports, ReadMidiPorts)},
                    {"map", empty, Restart(MidiMapSchema()),
                     Into(&Settings::midi_map, ReadMidiMap)}},
       .error_codes = rate_errors,
       .check = CheckEventOutput("/outputs/midi")},
      {.path = "/outputs/rdm",
       .settings =
           {{"enabled", defaults.rdm_enabled,
             Flag("Find RDM devices through Art-Net gateways, USB DMX "
                  "devices "
                  "and the RDMnet Broker, and let consoles read and set "
                  "their parameters."),
             Into(&Settings::rdm_enabled)},
            {"exclude", empty,
             Restart({{"type", "array"},
                      {"maxItems", kPortAddresses.last + 1},
                      {"items",
                       {{"type", "integer"},
                        {"minimum", kPortAddresses.first},
                        {"maximum", kPortAddresses.last},
                        {"description", "A Port-Address."}}},
                      {"description",
                       "Art-Net Port-Addresses (0-32767) without RDM, for "
                       "lines whose devices misbehave when they get it."}}),
             Into(&Settings::rdm_excluded)},
            {"rdmnet_scope", defaults.rdmnet_scope,
             Restart({{"type", "string"},
                      {"minLength", 1},
                      {"maxLength", 62},
                      {"description",
                       "The scope whose RDMnet Broker the server uses."}}),
             Into(&Settings::rdmnet_scope, ReadScope)},
            {"rdmnet_broker", "",
             Restart({{"type", "string"},
                      {"maxLength", 270},
                      {"description",
                       "The RDMnet Broker as <host>:<port>; empty: the one "
                       "that the network announces for the scope."}}),
             Into(&Settings::rdmnet_broker, ReadBroker)}},
       .error_codes = {{"bad_address", {"value"}}}},
      {.path = "/inputs/midi",
       .settings = {{"ports", none,
                     Restart(MidiPortsSchema(
                         "The MIDI inputs whose messages go to the consoles as "
                         "feedback, by number (0-255); give a device the "
                         "number of its output.")),
                     Into(&Settings::midi_inputs, ReadMidiPorts)}}},
      {.path = "/inputs/osc",
       .settings = {{"port", defaults.osc_input_port,
                     Restart(Port("UDP port for OSC messages, which go to "
                                  "the consoles as feedback; 0: none.")),
                     Into(&Settings::osc_input_port)}}},
      {.path = "/discovery",
       .settings = {{"enabled", defaults.discovery_enabled,
                     Flag("Look for the devices behind the server: ask Art-Net "
                          "nodes all the time and not only while Art-Net is "
                          "sent, listen for sACN sources, browse for OSC "
                          "devices, and ask MIDI devices who they are. RDM has "
                          "its own switch, /outputs/rdm/enabled."),
                     Into(&Settings::discovery_enabled)}}},
      {.path = "/limits", .settings = {}},  // all in LiveSettings
      {.path = "/feedback",
       .settings = {{"routes", empty, Restart(FeedbackRoutesSchema()),
                     Into(&Settings::feedback_routes, ReadFeedbackRoutes)}}},
  };
}

// Reads the node's settings from its effective subtree.
void Read(const Node& node, const Json& subtree, Settings& settings,
          std::vector<ValueError>& errors) {
  for (const Setting& setting : node.settings) {
    if (setting.key.empty()) {
      setting.read(subtree, node.path, settings, errors);
    } else {
      setting.read(subtree[setting.key],
                   absl::StrCat(node.path, "/", setting.key), settings, errors);
    }
  }
}

config::ConfigNode ToConfigNode(const Node& node, const LiveSettings& live) {
  config::ConfigNode config{.path = node.path,
                            .schema = Object(Json::object()),
                            .defaults = Json::object(),
                            .check = nullptr,
                            .apply = nullptr,
                            .retired = node.retired};
  for (const Setting& setting : node.settings) {
    if (setting.key.empty()) {
      config.schema = setting.schema;
      config.defaults = setting.initial;
    } else {
      config.schema["properties"][setting.key] = setting.schema;
      config.defaults[setting.key] = setting.initial;
    }
  }
  if (!node.error_codes.is_null()) {
    config.schema["x-error-codes"] = node.error_codes;
  }
  config.check = [node](const Json& subtree) {
    std::vector<ValueError> errors;
    Settings unused;
    Read(node, subtree, unused, errors);
    if (node.check) {
      for (ValueError& error : node.check(subtree)) {
        errors.push_back(std::move(error));
      }
    }
    return errors;
  };
  std::vector<config::LiveParam*> params;
  for (config::LiveParam* param : live.all) {
    if (param->node() != node.path) continue;
    config.schema["properties"][param->key()] = param->Schema();
    config.defaults[param->key()] = param->Initial();
    params.push_back(param);
  }
  if (!params.empty()) {
    config.apply = [params = std::move(params)](const Json& subtree) {
      for (config::LiveParam* param : params) {
        param->Set(subtree[param->key()]);
      }
    };
  }
  return config;
}

}  // namespace

std::map<std::string, std::string> RenamedSettings() {
  // Until 0.4.8 the names carried the units.
  return {{"idle_s", "idle_timeout"},
          {"max_rate_hz", "max_rate"},
          {"min_rate_hz", "min_rate"},
          {"next_hop_silence_s", "next_hop_silence"},
          {"osc_path_bytes", "osc_path_length"},
          {"osc_refresh_s", "osc_refresh"},
          {"osc_timeout_ms", "osc_timeout"},
          {"poll_ms", "poll_interval"},
          {"rdm_timeout_ms", "rdm_timeout"}};
}

absl::Status RegisterSettings(config::ConfigStore& store, const Json& flags,
                              LiveSettings& live) {
  for (const Node& node : Nodes()) {
    const Json* given = config::Find(flags, *config::ParsePointer(node.path));
    const config::ConfigNode config = ToConfigNode(node, live);
    if (absl::Status status =
            store.Register(config, given != nullptr ? *given : Json::object());
        !status.ok()) {
      return Explain(status);
    }
    if (config.apply) config.apply(store.Get(node.path).value());
  }
  return absl::OkStatus();
}

absl::StatusOr<Settings> ReadSettings(const Json& cfg) {
  Settings settings;
  std::vector<ValueError> errors;
  for (const Node& node : Nodes()) {
    Read(node, *config::Find(cfg, *config::ParsePointer(node.path)), settings,
         errors);
  }
  if (!errors.empty()) return config::ValidationFailed(errors);
  return settings;
}

}  // namespace wsc_server

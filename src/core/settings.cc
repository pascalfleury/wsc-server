#include "src/core/settings.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc/transport.h"
#include "src/config/config_error.h"
#include "src/config/json_pointer.h"
#include "src/platform/net_interfaces.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server {
namespace {

using config::Json;
using config::ValueError;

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

absl::StatusOr<std::array<uint8_t, 4>> ParseInterface(std::string_view text) {
  if (text.empty()) return std::array<uint8_t, 4>{};
  const absl::StatusOr<wsc::Ipv4AddrData> addr =
      wsc::ParseIpv4AddrData(text, 0);
  if (!addr.ok() || text.find(':') != std::string_view::npos) {
    return absl::InvalidArgumentError(
        absl::StrCat("\"", text, "\" is not a.b.c.d"));
  }
  return std::array<uint8_t, 4>{(*addr)[0], (*addr)[1], (*addr)[2], (*addr)[3]};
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
  if (!ParseInterface(interface).ok()) {
    errors.push_back(
        {.path = "/inputs/sacn/interface",
         .code = "bad_address",
         .message = absl::StrCat("\"", interface, "\" is not a.b.c.d"),
         .params = {{"value", interface}}});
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
      {"additionalProperties",
       Object(
           {{"kind",
             {{"type", "string"},
              {"enum", std::move(kinds)},
              {"description", "The widget's kind; auto: the detected one."}}},
            {"universes",
             {{"type", "array"},
              {"items",
               {{"type", "integer"}, {"minimum", 0}, {"maximum", 65535}}},
              {"description", "Output n plays universes[n]."}}}})}};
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
  const std::array<config::ConfigNode, 5> nodes = {{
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
                    {"port", defaults.port},
                    {"api_port", defaults.api_port},
                    {"bind_address", ""}},
       .check = nullptr,
       .apply = nullptr},
      {.path = "/outputs/sacn",
       .schema =
           Object({{"merge", Merge()}, {"loss_action", LossActionSchema()}}),
       .defaults = {{"merge", "htp"}, {"loss_action", "hold"}},
       .check = nullptr,
       .apply = nullptr},
      {.path = "/outputs/artnet",
       .schema = Object(
           {{"merge", Merge()},
            {"loss_action", LossActionSchema()},
            {"sync", Restart({{"type", "boolean"},
                              {"description",
                               "Broadcast an ArtSync after each round of "
                               "ArtDmx."}})},
            {"strict",
             Restart({{"type", "boolean"},
                      {"description",
                       "Follow Art-Net 4 to the letter instead of doing as "
                       "QLC+ does (D-38)."}})}}),
       .defaults = {{"merge", "htp"},
                    {"loss_action", "hold"},
                    {"sync", false},
                    {"strict", false}},
       .check = nullptr,
       .apply = nullptr},
      {.path = "/inputs/sacn",
       .schema =
           [] {
             Json schema = Object(
                 {{"routes",
                   Restart({{"type", "array"},
                            {"items", {{"type", "string"}}},
                            {"description",
                             "<in>:<out> sends input universe <in> on as sACN "
                             "universe <out> (multicast); <in>:<out>@a.b.c.d"
                             "[:port] sends it unicast."}})},
                  {"interface",
                   Restart({{"type", "string"},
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
      .artnet_arbitration = ToArbitration(artnet["merge"]),
      .artnet_loss_action = ToLossAction(artnet["loss_action"]),
      .artnet_sync = artnet["sync"].get<bool>(),
      .artnet_strict = artnet["strict"].get<bool>(),
      .sacn_input = {},
      .sacn_input_interface = {},
      .usb_dmx = {},
  };
  for (const auto& [key, device] : cfg["usb_dmx"]["devices"].items()) {
    const std::string kind = device.value("kind", "auto");
    settings.usb_dmx.devices.push_back(
        {.device = key,
         .kind = kind == "auto" ? std::nullopt : usb_dmx::ParseWidgetKind(kind),
         .universes = device.value("universes", std::vector<uint16_t>{})});
  }
  // The nodes' checks passed: these parse.
  for (const Json& route : input["routes"]) {
    absl::StatusOr<SacnInputRoute> parsed =
        ParseSacnInputRoute(route.get<std::string>());
    if (!parsed.ok()) return parsed.status();
    settings.sacn_input.push_back(*parsed);
  }
  absl::StatusOr<std::array<uint8_t, 4>> interface =
      ParseInterface(input["interface"].get<std::string>());
  if (!interface.ok()) return interface.status();
  settings.sacn_input_interface = *interface;
  return settings;
}

}  // namespace wsc_server

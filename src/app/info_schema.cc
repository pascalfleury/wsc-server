#include "src/app/info_schema.h"

#include <string_view>
#include <utility>

#include "src/common/config_error.h"

namespace wsc_server::info_schema {
namespace {

using config::Json;

Json Typed(Json type, std::string_view description) {
  return {{"type", std::move(type)}, {"description", description}};
}

Json Text(std::string_view description) { return Typed("string", description); }

Json Number(std::string_view description) {
  return Typed("integer", description);
}

Json Flag(std::string_view description) {
  return Typed("boolean", description);
}

Json Time(std::string_view description) {
  Json schema = Text(description);
  schema["format"] = "date-time";
  return schema;
}

Json OneOf(Json values, std::string_view description) {
  Json schema = Text(description);
  schema["enum"] = std::move(values);
  return schema;
}

Json OrNull(Json schema) {
  schema["type"] = Json::array({schema["type"], "null"});
  return schema;
}

Json Object(Json properties, std::string_view description = "") {
  Json schema = {{"type", "object"},
                 {"properties", std::move(properties)},
                 {"additionalProperties", false}};
  if (!description.empty()) schema["description"] = description;
  return schema;
}

Json ListOf(Json items, std::string_view description) {
  Json schema = Typed("array", description);
  schema["items"] = std::move(items);
  return schema;
}

// The "devices" of a protocol: the entries of its DeviceTable (F-54).
Json Devices(Json address, Json details) {
  return ListOf(
      Object({{"protocol", Text("The protocol it was found with.")},
              {"id", Text("Names the device in its protocol.")},
              {"name", Text("Its name; left out when it has none.")},
              {"address", Object(std::move(address), "Where it is.")},
              {"details",
               Object(std::move(details), "What else it says about itself.")}}),
      "The devices found.");
}

Json UsbPortState() {
  return OneOf({"unassigned", "ready", "offline", "error"},
               "unassigned: no universe is set for it; ready: waits for "
               "levels; offline: the device is unplugged; error: the last "
               "write failed.");
}

Json UsbDeviceState() {
  return OneOf({"present", "probing", "gone", "no_access"},
               "probing: being asked what it is; gone: unplugged, but "
               "universes are set for it; no_access: the operating system "
               "refuses to open it.");
}

// The ports of one direction.
Json MidiPorts(std::string_view description) {
  return Object(
      {{"devices",
        ListOf(Object({{"id", Text("Name and place: name@location.")},
                       {"name", Text("The name.")},
                       {"ports", ListOf(Number("A number."),
                                        "The numbers it is open as.")}}),
               "The ports of the computer.")},
       {"ports",
        {{"type", "object"},
         {"description", "The configured ports, by number."},
         {"additionalProperties",
          Object({{"name", Text("The name or id that is configured.")},
                  {"online", Flag("Whether the port is there.")}})}}}},
      description);
}

// What a server reaches (D-46): src/peers/reach.h.
Json Reach(std::string_view description) {
  return Object(
      {{"id", Text("The server's ID.")},
       {"port", Number("The port of its WebSocket endpoint.")},
       {"outputs", ListOf(Text("A protocol."), "The outputs it has.")},
       {"networks",
        ListOf(Object({{"address", Text("The server's address there.")},
                       {"netmask", Text("The netmask.")}}),
               "The IPv4 networks it is in.")},
       {"dongles",
        ListOf(Object({{"usb", Text("USB ID, vid:pid.")},
                       {"universes", ListOf(Number("A universe."),
                                            "The universes it plays.")}}),
               "Its USB DMX devices.")}},
      description);
}

}  // namespace

Json Metrics() {
  const auto counters = [](std::string_view since) {
    return Typed("object", since);  // open: the names come from the shows
  };
  return Object(
      {{"since_start",
        counters("Counters since the process started: objects in objects, "
                 "with a whole number at each end.")},
       {"since_restart",
        counters("The same counters since the last restart.")}});
}

Json Server() {
  return Object(
      {{"id", Text("The server's ID; it never changes.")},
       {"name", Text("The display name.")},
       {"version", Text("The version of the program.")},
       {"generation", Number("1 when the process starts, one more after each "
                             "restart.")},
       {"started", Time("When the server last started or restarted (UTC).")},
       {"port", Number("The port of the WebSocket endpoint in use.")},
       {"api_port", Number("The port of the JSON API in use.")},
       {"last_restart",
        OrNull(Object({{"error", Text("Why the settings could not start.")},
                       {"at", Time("When they were tried (UTC).")}},
                      "The last restart that could not start the settings "
                      "asked for; null: none since they last started."))}});
}

Json Config() {
  return Object(
      {{"pending_restart",
        ListOf(Object({{"path", Text("The setting, a JSON Pointer in cfg.")},
                       {"saved", {{"description", "The value that is saved."}}},
                       {"running", {{"description", "The value in use."}}},
                       {"api", Flag("Whether the JSON API restarts too.")}}),
               "The settings that wait for a restart.")},
       {"api_restart",
        Flag("Whether the next restart also restarts the JSON API.")}});
}

Json Interfaces() {
  return ListOf(
      Object({{"name", Text("The name, for /server/interfaces.")},
              {"address", OrNull(Text("The IPv4 address; null: the interface "
                                      "is configured but not there."))},
              {"netmask", OrNull(Text("The netmask."))},
              {"used", Flag("Whether the outputs use it.")}}),
      "The network interfaces.");
}

Json Sessions() {
  return ListOf(Object({{"transport", OneOf({"websocket", "webrtc"},
                                            "How the console is connected.")},
                        {"peer", Text("The console's address and port.")},
                        {"since", Time("When it connected (UTC).")}}),
                "The consoles that are connected.");
}

Json UsbDmx() {
  const Json port = Object(
      {{"port_id", Number("Names the port while the process runs.")},
       {"index", Number("The output of the device, from 0.")},
       {"universe", OrNull(Number("The universe it plays; null: none."))},
       {"state", UsbPortState()},
       {"error", Text("The last error; empty: none.")}});
  const Json device = Object(
      {{"key", Text("Names the device in the settings.")},
       {"by_serial",
        Flag("Whether it is known by its serial number, not by its socket.")},
       {"usb_id", Text("USB ID, vid:pid.")},
       {"manufacturer", Text("The manufacturer.")},
       {"product", Text("The product name.")},
       {"serial", Text("The serial number.")},
       {"port_path", Text("Where the operating system has it.")},
       {"kind", Text("The kind of widget; empty: not recognised.")},
       {"confidence",
        OneOf({"identified", "probed", "candidate", "unrecognised"},
              "How sure the kind is.")},
       {"state", UsbDeviceState()},
       {"error", Text("Why it cannot be used; empty: it can.")},
       {"ports", ListOf(port, "Its DMX outputs.")}});
  const Json warning = Object(
      {{"kind",
        OneOf({"socket_keyed", "maybe_moved", "serial_shared"},
              "socket_keyed: a universe goes to whatever is in a USB socket; "
              "maybe_moved: such a device seems to have changed its socket; "
              "serial_shared: two devices have the same serial number.")},
       {"devices", ListOf(Text("A key."), "The devices it is about.")},
       {"message", Text("The warning in English.")}});
  return Object(
      {{"devices", ListOf(device, "The USB DMX devices.")},
       {"warnings", ListOf(warning, "Devices that may be mixed up.")}});
}

Json Midi() {
  const auto numbers = [](std::string_view description) {
    return ListOf(Number("A number."), description);
  };
  return Object(
      {{"devices",
        Devices(
            {{"port_index", numbers("Its numbers as an output.")},
             {"input_index", numbers("Its numbers as an input.")}},
            {{"output", Flag("Whether it takes MIDI.")},
             {"input", Flag("Whether it sends MIDI.")},
             {"manufacturer", Text("MIDI manufacturer ID, in hexadecimal.")},
             {"family", Number("The family code.")},
             {"model", Number("The model code.")},
             {"version", Text("The version of its software.")}})},
       {"outputs", MidiPorts("The MIDI outputs.")},
       {"inputs", MidiPorts("The MIDI inputs.")}});
}

Json Rdm() {
  Json devices =
      Devices({{"ip", Text("The Art-Net gateway.")},
               {"port_address", Number("The universe on the Art-Net gateway.")},
               {"usb_id", Text("USB ID of the USB DMX device, vid:pid.")},
               {"port_id", Number("The port of the USB DMX device.")},
               {"gateway", Text("UID of the RDMnet gateway.")},
               {"endpoint", Number("The endpoint of the RDMnet gateway.")}},
              Json::object());
  Json& entry = devices["items"]["properties"];
  entry.erase("details");
  entry.erase("name");
  entry["last_seen"] = Time("When it last answered (UTC).");
  return OrNull(Object(
      {{"uid", Text("The RDM UID of the server.")},
       {"rdmnet_broker",
        OrNull(Text("The RDMnet Broker it is connected to; null: none."))},
       {"devices", std::move(devices)}},
      "Null when the RDM output did not answer in time."));
}

Json Placement() {
  return Reach("What this server reaches, for the other servers.");
}

Json Peers() {
  return ListOf(Reach("What the server reaches."),
                "The other servers on the network.");
}

Json Wsc() {
  return Object(
      {{"servers",
        ListOf(
            Object({{"name", Text("The name it announces; empty: none.")},
                    {"id", Text("The server's ID; empty: not known yet.")},
                    {"api", Text("Its JSON API, host:port.")},
                    {"url", Text("Its WebSocket endpoint, as the next hop "
                                 "takes it; empty: not known yet.")},
                    {"connected",
                     Flag("Whether it answers; it is asked every second.")}}),
            "The other servers that were found or are listed as peers.")}},
      "The servers that packets can be passed on to.");
}

Json Artnet() {
  const Json port =
      Object({{"port", Number("The number of the port.")},
              {"output", Number("The universe that it puts out.")},
              {"input", Number("The universe that it takes in.")}});
  return Object(
      {{"devices",
        Devices({{"ip", Text("The IP address.")},
                 {"bind_index", Number("The part of a device with several.")}},
                {{"short_name", Text("The short name.")},
                 {"ports", ListOf(port, "Its ports.")},
                 {"rdm", Flag("Whether it can do RDM.")},
                 {"firmware", Number("The version of its firmware.")},
                 {"oem", Text("OEM code, in hexadecimal.")},
                 {"esta", Text("ESTA manufacturer code, in hexadecimal.")},
                 {"mac", Text("The MAC address.")}})},
       {"broadcast", ListOf(Text("An address."),
                            "The addresses that Art-Net is broadcast to.")}});
}

Json Dmx512() {
  const Json port = Object({{"port_id", Number("As in /info/usb_dmx.")},
                            {"state", UsbPortState()},
                            {"universe", Number("The universe it plays.")}});
  return Object(
      {{"devices",
        Devices(
            {{"usb", Text("USB ID, vid:pid.")},
             {"port", Text("Where the operating system has it.")},
             {"port_index", ListOf(Number("A number."),
                                   "Its outputs, counted over all devices.")}},
            {{"manufacturer", Text("The manufacturer.")},
             {"serial", Text("The serial number.")},
             {"kind", Text("The kind of widget; empty: not recognised.")},
             {"state", UsbDeviceState()},
             {"ports", ListOf(port, "Its DMX outputs.")}})}});
}

Json Osc() {
  const Json method =
      Object({{"path", Text("The OSC address.")},
              {"type", Text("The OSC type tags of its arguments.")},
              {"access", Number("0: none, 1: read, 2: write, 3: both.")},
              {"range", Typed(Json::array({"array", "object"}),
                              "The values it takes, as OSCQuery gives them.")},
              {"description", Text("What it does, in the device's words.")}});
  return Object(
      {{"devices",
        Devices({{"host", Text("The host.")},
                 {"port", Number("The port.")},
                 {"service", Text("The mDNS service it was found with.")}},
                {{"osc_ip", Text("Where it takes OSC, when not at its host.")},
                 {"osc_port", Number("The port it takes OSC at.")},
                 {"osc_transport", Text("UDP or TCP.")},
                 {"methods", ListOf(method, "What it can do.")},
                 {"methods_left_out",
                  Number("Methods that are not listed: there are too "
                         "many.")}})}});
}

Json Sacn() {
  return Object(
      {{"devices",
        Devices({{"ip", Text("The IP address.")}},
                {{"universes",
                  ListOf(Number("A universe."), "The universes it sends.")},
                 {"more_universes",
                  Flag("Whether it sends more than those listed.")}})}});
}

}  // namespace wsc_server::info_schema

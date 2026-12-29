#include "src/app/info.h"

#include <array>
#include <chrono>
#include <cstdint>
#include <future>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc/status_macros.h"
#include "src/app/info_schema.h"
#include "src/common/host_port.h"
#include "src/core/version.h"
#include "src/midi/midi.h"
#include "src/outputs/device_table.h"
#include "src/platform/ip_address.h"
#include "src/platform/net_interfaces.h"
#include "src/usb_dmx/api/usb_id.h"

namespace wsc_server {
namespace {

using config::Json;
using usb_dmx::DeviceState;
using usb_dmx::IdentityWarningKind;
using usb_dmx::PortState;

constexpr auto kStrandWait = std::chrono::seconds(1);

std::string Timestamp(absl::Time t) {
  return absl::FormatTime(absl::RFC3339_full, t, absl::UTCTimeZone());
}

// Stable names: clients key their own texts on them.
const char* Name(DeviceState state) {
  switch (state) {
    case DeviceState::kPresent:
      return "present";
    case DeviceState::kProbing:
      return "probing";
    case DeviceState::kGone:
      return "gone";
    case DeviceState::kNoAccess:
      return "no_access";
  }
  return "unknown";
}

const char* Name(PortState state) {
  switch (state) {
    case PortState::kUnassigned:
      return "unassigned";
    case PortState::kReady:
      return "ready";
    case PortState::kOffline:
      return "offline";
    case PortState::kError:
      return "error";
  }
  return "unknown";
}

const char* Name(IdentityWarningKind kind) {
  switch (kind) {
    case IdentityWarningKind::kSocketKeyed:
      return "socket_keyed";
    case IdentityWarningKind::kMaybeMoved:
      return "maybe_moved";
    case IdentityWarningKind::kSerialShared:
      return "serial_shared";
  }
  return "unknown";
}

}  // namespace

Json SessionsJson(const std::vector<WsServer::SessionInfo>& sessions) {
  Json list = Json::array();
  for (const WsServer::SessionInfo& s : sessions) {
    list.push_back({{"transport",
                     s.transport == WsServer::SessionInfo::Transport::kWebSocket
                         ? "websocket"
                         : "webrtc"},
                    {"peer", s.peer},
                    {"since", Timestamp(s.since)}});
  }
  return list;
}

Json UsbDmxJson(const usb_dmx::DeviceList& table) {
  Json devices = Json::array();
  for (const usb_dmx::DeviceEntry& d : table.devices) {
    Json ports = Json::array();
    for (const usb_dmx::DmxPortEntry& p : d.ports) {
      ports.push_back({{"port_id", p.port_id},
                       {"index", p.index},
                       {"universe", p.universe ? Json(*p.universe) : Json()},
                       {"state", Name(p.state)},
                       {"error", p.error}});
    }
    devices.push_back({{"key", d.key},
                       {"by_serial", d.by_serial},
                       {"usb_id", ToString(d.id)},
                       {"manufacturer", d.manufacturer},
                       {"product", d.product},
                       {"serial", d.serial},
                       {"port_path", d.port_path},
                       {"kind", d.kind},
                       {"confidence", d.confidence},
                       {"state", Name(d.state)},
                       {"error", d.error},
                       {"ports", std::move(ports)}});
  }
  Json warnings = Json::array();
  for (const usb_dmx::IdentityWarning& w : table.warnings) {
    warnings.push_back({{"kind", Name(w.kind)},
                        {"devices", w.devices},
                        {"message", w.message}});
  }
  return {{"devices", std::move(devices)}, {"warnings", std::move(warnings)}};
}

// The ports of one direction.
Json MidiJson(const MidiPorts::Table& table) {
  Json devices = Json::array();
  for (const MidiPorts::Device& device : table.devices) {
    devices.push_back({{"id", device.id},
                       {"name", device.name},
                       {"ports", std::vector<int>(device.ports.begin(),
                                                  device.ports.end())}});
  }
  Json ports = Json::object();
  for (const auto& [number, port] : table.ports) {
    ports[absl::StrCat(number)] = {{"name", port.name},
                                   {"online", port.online}};
  }
  return {{"devices", std::move(devices)}, {"ports", std::move(ports)}};
}

std::vector<DeviceTable::Device> UsbDmxDevices(
    const usb_dmx::DeviceList& table) {
  std::vector<DeviceTable::Device> devices;
  for (const usb_dmx::DeviceEntry& d : table.devices) {
    Json ports = Json::array();
    Json indices = Json::array();
    for (const usb_dmx::DmxPortEntry& p : d.ports) {
      Json port = {{"port_id", p.port_id}, {"state", Name(p.state)}};
      if (p.universe) port["universe"] = *p.universe;
      ports.push_back(std::move(port));
      indices.push_back(p.number);
    }
    devices.push_back({.id = d.key,
                       .name = d.product,
                       .address = {{"usb", ToString(d.id)},
                                   {"port", d.port_path},
                                   {"port_index", std::move(indices)}},
                       .details = {{"manufacturer", d.manufacturer},
                                   {"serial", d.serial},
                                   {"kind", d.kind},
                                   {"state", Name(d.state)},
                                   {"ports", std::move(ports)}}});
  }
  return devices;
}

std::vector<DeviceTable::Device> MidiDevices(const MidiPorts::Table& outputs,
                                             const MidiPorts::Table& inputs) {
  // shortcut: devices with the same name and no location, as WinMM gives them,
  // share an entry; number them when somebody has two.
  std::map<std::string, DeviceTable::Device> devices;
  const auto add = [&devices](const MidiPorts::Table& table, const char* index,
                              const char* direction) {
    for (const MidiPorts::Device& device : table.devices) {
      DeviceTable::Device& entry =
          devices
              .try_emplace(
                  device.id,
                  DeviceTable::Device{
                      .id = device.id,
                      .name = device.name,
                      .address = {{"port_index", Json::array()},
                                  {"input_index", Json::array()}},
                      .details = {{"output", false}, {"input", false}}})
              .first->second;
      entry.details[direction] = true;
      for (const uint8_t port : device.ports) {
        entry.address[index].push_back(port);
      }
      if (!device.identity) continue;
      const midi::Identity& identity = *device.identity;
      std::string manufacturer;
      for (const uint8_t byte : identity.manufacturer) {
        absl::StrAppend(&manufacturer, absl::Hex(byte, absl::kZeroPad2));
      }
      entry.details["manufacturer"] = std::move(manufacturer);
      entry.details["family"] = identity.family;
      entry.details["model"] = identity.model;
      entry.details["version"] = absl::StrJoin(
          identity.version, ".", [](std::string* out, uint8_t part) {
            absl::StrAppend(out, static_cast<int>(part));
          });
    }
  };
  add(outputs, "port_index", "output");
  add(inputs, "input_index", "input");
  std::vector<DeviceTable::Device> list;
  list.reserve(devices.size());
  for (auto& [id, device] : devices) list.push_back(std::move(device));
  return list;
}

Json RdmJson(const rdm::Uid& server, const std::vector<RdmDevice>& devices,
             const std::optional<rdmnet::BrokerAddress>& broker) {
  Json list = Json::array();
  for (const RdmDevice& device : devices) {
    Json entry = RdmDeviceJson(device);
    entry["last_seen"] = Timestamp(device.last_seen);
    list.push_back(std::move(entry));
  }
  return {{"uid", rdm::ToString(server)},
          {"rdmnet_broker", broker ? Json(rdmnet::ToString(*broker)) : Json()},
          {"devices", std::move(list)}};
}

absl::Time WallTime::Of(absl::Time time) const {
  const absl::Duration offset = absl::Now() - clock_.Now();
  const absl::MutexLock lock(mutex_);
  if (absl::AbsDuration(offset - offset_) > absl::Seconds(1)) offset_ = offset;
  return time + offset_;
}

void ServerStatus::Started(uint64_t generation, uint16_t ws_port,
                           uint16_t api_port, bool as_asked) {
  const absl::MutexLock lock(mutex_);
  if (as_asked) last_restart_.reset();
  generation_ = generation;
  started_ = clock_.Now();
  ws_port_ = ws_port;
  api_port_ = api_port;
}

void ServerStatus::Failed(const absl::Status& error) {
  const absl::MutexLock lock(mutex_);
  last_restart_ = {.error = std::string(error.message()), .at = clock_.Now()};
}

void ServerStatus::StateChanged() {
  const absl::MutexLock lock(mutex_);
  state_changed_ = clock_.Now();
}

std::string ServerStatus::StateUpdated() const {
  const absl::MutexLock lock(mutex_);
  return Timestamp(wall_.Of(state_changed_));
}

uint64_t ServerStatus::generation() const {
  const absl::MutexLock lock(mutex_);
  return generation_;
}

Json ServerStatus::ToJson() const {
  const absl::MutexLock lock(mutex_);
  Json last_restart;
  if (last_restart_) {
    last_restart = {{"error", last_restart_->error},
                    {"at", Timestamp(wall_.Of(last_restart_->at))}};
  }
  return {{"generation", generation_},
          {"started", Timestamp(wall_.Of(started_))},
          {"port", ws_port_},
          {"api_port", api_port_},
          {"last_restart", std::move(last_restart)}};
}

Json MetricsJson(const std::vector<Metrics::Sample>& samples) {
  Json since_start = Json::object();
  Json since_restart = Json::object();
  for (const Metrics::Sample& sample : samples) {
    config::Make(since_start, sample.path) = sample.since_start;
    config::Make(since_restart, sample.path) = sample.since_restart;
  }
  return {{"since_start", std::move(since_start)},
          {"since_restart", std::move(since_restart)}};
}

absl::Status RegisterProcessInfo(config::LiveTree& info, const Uuid& server_id,
                                 const Value<std::string>& name,
                                 const config::ConfigStore& store,
                                 const ServerStatus& status,
                                 const Metrics& metrics,
                                 const NetworkInterfaces& network) {
  RETURN_IF_ERROR(
      info.Register({.path = "/metrics",
                     .schema = info_schema::Metrics(),
                     .get = [&metrics] { return MetricsJson(metrics.Read()); },
                     .slow = true}));
  RETURN_IF_ERROR(
      info.Register({.path = "/server",
                     .schema = info_schema::Server(),
                     .get = [id = server_id.ToString(), &name, &status] {
                       Json server = status.ToJson();
                       server["id"] = id;
                       server["name"] = name.Get();
                       server["version"] = Version();
                       return server;
                     }}));
  RETURN_IF_ERROR(info.Register(
      {.path = "/config", .schema = info_schema::Config(), .get = [&store] {
         Json pending = store.PendingRestart();
         bool api = false;
         for (const Json& value : pending) {
           api = api || value["api"] == true;
         }
         return Json(
             {{"pending_restart", std::move(pending)}, {"api_restart", api}});
       }}));
  return info.Register(
      {.path = "/interfaces",
       .schema = info_schema::Interfaces(),
       .get = [&network] {
         Json list = Json::array();
         for (const NetworkInterfaces::Listed& listed : network.All()) {
           Json entry = {{"name", listed.name},
                         {"address", nullptr},
                         {"netmask", nullptr},
                         {"used", listed.used}};
           if (listed.interface) {
             entry["address"] = ToString(listed.interface->address);
             entry["netmask"] = ToString(listed.interface->netmask);
           }
           list.push_back(std::move(entry));
         }
         return list;
       }});
}

absl::Status RegisterGenerationInfo(config::LiveNodes& info,
                                    GenerationInfo sources) {
  const auto wall = std::make_shared<const WallTime>(sources.clock);
  RETURN_IF_ERROR(info.Register({.path = "/sessions",
                                 .schema = info_schema::Sessions(),
                                 .get = [&ws = sources.ws, wall] {
                                   std::vector<WsServer::SessionInfo> sessions =
                                       ws.Sessions();
                                   for (auto& s : sessions) {
                                     s.since = wall->Of(s.since);
                                   }
                                   return SessionsJson(sessions);
                                 }}));
  RETURN_IF_ERROR(info.Register({.path = "/usb_dmx",
                                 .schema = info_schema::UsbDmx(),
                                 .get = [&usb_dmx = sources.usb_dmx] {
                                   return UsbDmxJson(usb_dmx.Table());
                                 }}));
  RETURN_IF_ERROR(info.Register(
      {.path = "/midi",
       .schema = info_schema::Midi(),
       .get = [&midi = sources.midi, &devices = sources.midi_devices] {
         return Json{{"devices", devices.Entries()},
                     {"outputs", MidiJson(midi.Outputs())},
                     {"inputs", MidiJson(midi.Inputs())}};
       }}));
  RETURN_IF_ERROR(info.Register(
      {.path = "/rdm",
       .schema = info_schema::Rdm(),
       .get = [&rdm = sources.rdm, rdmnet = sources.rdmnet, wall] {
         // The devices live on the output's strand. Shared: the post may run
         // after a timed-out wait.
         auto promise = std::make_shared<std::promise<Json>>();
         std::future<Json> result = promise->get_future();
         rdm.WithDevices([promise, wall, rdmnet,
                          uid = rdm.uid()](std::vector<RdmDevice> devices) {
           for (RdmDevice& device : devices) {
             device.last_seen = wall->Of(device.last_seen);
           }
           promise->set_value(
               RdmJson(uid, devices,
                       rdmnet != nullptr ? rdmnet->broker() : std::nullopt));
         });
         if (result.wait_for(kStrandWait) != std::future_status::ready) {
           return Json();
         }
         return result.get();
       }}));
  RETURN_IF_ERROR(info.Register(
      {.path = "/placement",
       .schema = info_schema::Placement(),
       .get = [&usb_dmx = sources.usb_dmx, &network = sources.network,
               id = std::move(sources.id), port = sources.port,
               outputs = std::move(sources.outputs)] {
         return ToJson({.id = id,
                        .port = port,
                        .outputs = outputs,
                        .networks = network.current()->networks.value_or(
                            LocalNetworks({})),
                        .dongles = DonglesOf(usb_dmx.Table())});
       }}));
  RETURN_IF_ERROR(info.Register({.path = "/peers",
                                 .schema = info_schema::Peers(),
                                 .get = [peers = sources.peers] {
                                   Json list = Json::array();
                                   if (peers != nullptr) {
                                     for (const Reach& reach : peers->Known()) {
                                       list.push_back(ToJson(reach));
                                     }
                                   }
                                   return list;
                                 }}));
  RETURN_IF_ERROR(info.Register(
      {.path = "/wsc",
       .schema = info_schema::Wsc(),
       .get = [peers = sources.peers] {
         Json servers = Json::array();
         if (peers != nullptr) {
           for (const PeerDirectory::Server& server : peers->Servers()) {
             servers.push_back({{"name", server.name},
                                {"id", server.id},
                                {"api", server.api},
                                {"url", server.url},
                                {"connected", server.connected}});
           }
         }
         return Json{{"servers", servers}};
       }}));
  const auto devices = [&info](std::string path, Json schema,
                               const DeviceTable& table) {
    return info.Register(
        {.path = std::move(path), .schema = std::move(schema), .get = [&table] {
           return Json{{"devices", table.Entries()}};
         }});
  };
  RETURN_IF_ERROR(
      devices("/dmx512", info_schema::Dmx512(), sources.dmx512_devices));
  RETURN_IF_ERROR(devices("/osc", info_schema::Osc(), sources.osc_devices));
  RETURN_IF_ERROR(devices("/sacn", info_schema::Sacn(), sources.sacn_devices));
  return info.Register(
      {.path = "/artnet",
       .schema = info_schema::Artnet(),
       .get = [&devices = sources.artnet_devices, &network = sources.network] {
         Json broadcast = Json::array();
         const auto current = network.current();  // keeps the list alive
         for (const Ipv4Interface& iface : current->interfaces) {
           broadcast.push_back(ToString(DirectedBroadcast(iface)));
         }
         return Json{{"devices", devices.Entries()}, {"broadcast", broadcast}};
       }});
}

namespace {

Json Described(std::string_view type, std::string_view description) {
  return {{"type", type}, {"description", description}};
}

Json Object(Json properties) {
  return {{"type", "object"}, {"properties", std::move(properties)}};
}

using Streams = std::span<UniverseStream* const>;

// Runs `use` on the output's strand and waits for its result; nullopt when
// there is none in time. It may still run then, so it must own what it uses.
template <typename Result>
std::optional<Result> OnStrand(const WithStreams& with_streams,
                               std::function<Result(Streams)> use) {
  auto promise = std::make_shared<std::promise<Result>>();
  std::future<Result> result = promise->get_future();
  with_streams([promise, use = std::move(use)](Streams streams) {
    promise->set_value(use(streams));
  });
  if (result.wait_for(kStrandWait) != std::future_status::ready) {
    return std::nullopt;
  }
  return result.get();
}

absl::Status NoAnswer(std::string_view path) {
  return config::Error(config::kInternal, absl::StrCat(path, " did not answer"),
                       {});
}

config::ValueError ErrorAt(std::string_view path, const std::string& key,
                           std::string_view code, std::string_view message) {
  return {.path = absl::StrCat(
              path, config::FormatPointer(std::vector<std::string>{key})),
          .code = std::string(code),
          .message = std::string(message),
          .params = Json::object()};
}

// The check of a node whose keys a patch can only set to null.
std::function<absl::Status(const Json&)> OnlyNulls(const std::string& path,
                                                   const std::string& code,
                                                   const std::string& message) {
  return [=](const Json& patch) -> absl::Status {
    std::vector<config::ValueError> errors;
    if (!patch.is_object()) {
      errors.push_back({.path = path,
                        .code = "type",
                        .message = "the patch must be an object",
                        .params = {{"expected", Json::array({"object"})}}});
    } else {
      for (const auto& [name, value] : patch.items()) {
        if (!value.is_null()) {
          errors.push_back(ErrorAt(path, name, code, message));
        }
      }
    }
    return errors.empty() ? absl::OkStatus() : config::ValidationFailed(errors);
  };
}

std::string HeldKey(const StreamName& name) {
  return absl::StrCat(name.universe, "@", name.where);
}

}  // namespace

absl::Status RegisterStateUpdated(config::LiveNodes& state,
                                  const ServerStatus& status) {
  return state.Register(
      {.path = "/last_updated",
       .schema = {{"type", "string"},
                  {"format", "date-time"},
                  {"description",
                   "When an entry of the state tree last came, went or "
                   "changed, or the server last started (UTC)."}},
       .get = [&status] { return Json(status.StateUpdated()); }});
}

absl::Status RegisterLocks(config::LiveNodes& state, std::string_view output,
                           RangeLocks& locks, const WithStreams& with_streams) {
  const std::string path = absl::StrCat("/outputs/", output, "/locks");
  // The output's locks, by key.
  const auto by_key = [&locks, output = std::string(output)] {
    std::map<std::string, RangeLock> found;
    for (RangeLock& lock : locks.All()) {
      if (lock.stream.output != output) continue;
      std::string key =
          absl::StrCat(lock.stream.universe, ":", lock.range.first, "-",
                       lock.range.last, "@", lock.stream.where);
      found.try_emplace(std::move(key), std::move(lock));
    }
    return found;
  };
  return state.Register(
      {.path = path,
       .schema =
           {{"type", "object"},
            {"description",
             "Exclusive channel ranges whose owner was lost: they keep "
             "their loss values, also across restarts, until released by "
             "setting the key to null."},
            {"additionalProperties",
             Object(
                 {{"universe", Described("integer", "The universe.")},
                  {"first",
                   Described("integer", "The first channel of the range.")},
                  {"last",
                   Described("integer", "The last channel of the range.")},
                  {"on_loss",
                   Described("string",
                             "What the channels do: hold (keep the last "
                             "levels) or safe_value (send the safe values).")},
                  {"where", Described("string", "Where the stream goes.")}})}},
       .get =
           [by_key] {
             Json list = Json::object();
             for (const auto& [key, lock] : by_key()) {
               list[key] = {{"universe", lock.stream.universe},
                            {"first", lock.range.first},
                            {"last", lock.range.last},
                            {"on_loss", ToString(lock.range.on_loss)},
                            {"where", lock.stream.where}};
             }
             return list;
           },
       .patch = [by_key, &locks, with_streams,
                 path](const Json& patch) -> absl::Status {
         // Releasing a lock that is not there changes nothing. On the strand,
         // or a stream could start with a lock that is being released.
         const std::optional<bool> done = OnStrand<bool>(
             with_streams, [patch, by_key, &locks](Streams streams) {
               for (const auto& [key, lock] : by_key()) {
                 if (!patch.contains(key)) continue;
                 // Its stream may not have started since the restart.
                 locks.Release(lock.stream, lock.range.first, lock.range.last);
                 for (UniverseStream* stream : streams) {
                   if (stream->name() == lock.stream) {
                     stream->Release(lock.range.first, lock.range.last);
                   }
                 }
               }
               return true;
             });
         return done ? absl::OkStatus() : NoAnswer(path);
       },
       .check = OnlyNulls(path, "release_only",
                          "a lock can only be released: set it to null")});
}

absl::Status RegisterHeld(config::LiveNodes& state, std::string_view output,
                          const WithStreams& with_streams) {
  const std::string path = absl::StrCat("/outputs/", output, "/held");
  return state.Register(
      {.path = path,
       .schema = {{"type", {"object", "null"}},
                  {"description",
                   "Streams that no source feeds any more and that keep "
                   "sending their last levels (loss_action \"hold\"), until a "
                   "source feeds them again or they are ended by setting the "
                   "key to null."},
                  {"additionalProperties",
                   Object({{"universe", Described("integer", "The universe.")},
                           {"where",
                            Described("string", "Where the stream goes.")},
                           {"locked",
                            Described("boolean",
                                      "Whether it has locked channels: release "
                                      "them before it can end.")}})}},
       .get =
           [with_streams] {
             return OnStrand<Json>(
                        with_streams,
                        [](Streams streams) {
                          Json list = Json::object();
                          for (const UniverseStream* stream : streams) {
                            if (!stream->held()) continue;
                            const StreamName& name = stream->name();
                            list[HeldKey(name)] = {
                                {"universe", name.universe},
                                {"where", name.where},
                                {"locked", !stream->Locks().empty()}};
                          }
                          return list;
                        })
                 .value_or(Json());
           },
       .patch = [with_streams, path](const Json& patch) -> absl::Status {
         // Ending a stream that is not held, or gone, changes nothing.
         const auto errors = OnStrand<std::vector<config::ValueError>>(
             with_streams, [patch, path](Streams streams) {
               std::vector<config::ValueError> locked;
               for (UniverseStream* stream : streams) {
                 const std::string key = HeldKey(stream->name());
                 if (!stream->held() || !patch.contains(key)) continue;
                 if (!stream->End()) {
                   locked.push_back(ErrorAt(
                       path, key, "locked",
                       "the stream has locked channels: release them first"));
                 }
               }
               return locked;
             });
         if (!errors) return NoAnswer(path);
         return errors->empty() ? absl::OkStatus()
                                : config::ValidationFailed(*errors);
       },
       .check = OnlyNulls(path, "end_only",
                          "a held stream can only be ended: set it to null")});
}

}  // namespace wsc_server

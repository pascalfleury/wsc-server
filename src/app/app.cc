#include "src/app/app.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/memory/memory.h"
#include "absl/random/random.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/escaping.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/time/time.h"
#include "libwsc/status_macros.h"
#include "libwsc/types.h"
#include "libwsc/wsc_constants.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/ws_server.h"
#include "src/api/api_server.h"
#include "src/app/info.h"
#include "src/config/live_tree.h"
#include "src/core/identity.h"
#include "src/core/version.h"
#include "src/discovery/mdns_announcer.h"
#include "src/discovery/mdns_browser.h"
#include "src/e131/e131.h"
#include "src/feedback/feedback.h"
#include "src/feedback/feedback_router.h"
#include "src/feedback/feedback_session.h"
#include "src/memory/frame_pool.h"
#include "src/midi/midi.h"
#include "src/midi_ports/midi_ports.h"
#include "src/midi_ports/midi_system.h"
#include "src/outputs/artnet/artnet_adapter.h"
#include "src/outputs/artnet/artnet_listener.h"
#include "src/outputs/artnet/artnet_streams.h"
#include "src/outputs/datagram_sender.h"
#include "src/outputs/device_table.h"
#include "src/outputs/dmx512/dmx512_adapter.h"
#include "src/outputs/local_networks.h"
#include "src/outputs/midi/midi_adapter.h"
#include "src/outputs/osc/osc_adapter.h"
#include "src/outputs/osc/osc_devices.h"
#include "src/outputs/rdm/rdm_adapter.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/outputs/rdm/rdm_query.h"
#include "src/outputs/sacn/sacn_adapter.h"
#include "src/outputs/sacn/sacn_discovery.h"
#include "src/outputs/sacn/sacn_streams.h"
#include "src/outputs/udp_sender.h"
#include "src/outputs/wsc/wsc_link.h"
#include "src/peers/peer_directory.h"
#include "src/peers/reach.h"
#include "src/platform/fine_timers.h"
#include "src/platform/net_interfaces.h"
#include "src/rdm/rdm.h"
#include "src/rdmnet/controller.h"
#include "src/rdmnet/link.h"
#include "src/routing/routed_session.h"
#include "src/routing/router.h"
#include "src/translators/midi/midi_to_wsc.h"
#include "src/translators/osc/osc_input.h"
#include "src/translators/sacn/sacn_input.h"
#include "src/usb_dmx/backend/backend.h"
#include "src/usb_dmx/usb_dmx_service.h"

namespace wsc_server {
namespace {

constexpr absl::Duration kSweepInterval = absl::Seconds(1);

// The networks of the interfaces, for the outputs' Place() (D-46); nullopt
// when the OS does not say, so that every target is here.
std::optional<LocalNetworks> NetworksOf(
    const absl::StatusOr<std::vector<Ipv4Interface>>& interfaces) {
  if (!interfaces.ok()) return std::nullopt;
  std::vector<Ipv4Network> networks;
  for (const Ipv4Interface& iface : *interfaces) {
    networks.push_back({.address = iface.address, .netmask = iface.netmask});
  }
  return LocalNetworks(std::move(networks));
}

// The outputs that are on, sorted, as the TXT record and /info/placement
// list them.
std::vector<std::string> OutputsOf(const Settings& settings) {
  std::vector<std::string> outputs;
  if (settings.artnet_enabled) outputs.emplace_back("artnet");
  for (const char* output : {"dmx512", "midi", "osc"}) {
    outputs.emplace_back(output);
  }
  if (settings.rdm_enabled) outputs.emplace_back("rdm");
  outputs.emplace_back("sacn");
  return outputs;
}

// The directed broadcast address of each interface, on the Art-Net port:
// Art-Net must not use 255.255.255.255.
std::vector<Ipv4Endpoint> ArtNetBroadcasts(
    const absl::StatusOr<std::vector<Ipv4Interface>>& interfaces) {
  if (!interfaces.ok()) {
    LOG(WARNING) << "Art-Net broadcasts nothing: " << interfaces.status();
    return {};
  }
  std::vector<Ipv4Endpoint> broadcasts;
  for (const Ipv4Interface& iface : *interfaces) {
    const Ipv4Endpoint to{.address = DirectedBroadcast(iface),
                          .port = artnet::kPort};
    LOG(INFO) << "Art-Net broadcasts on " << iface.name << " to "
              << static_cast<int>(to.address[0]) << '.'
              << static_cast<int>(to.address[1]) << '.'
              << static_cast<int>(to.address[2]) << '.'
              << static_cast<int>(to.address[3]);
    broadcasts.push_back(to);
  }
  if (broadcasts.empty()) {
    LOG(WARNING) << "Art-Net broadcasts nothing: no interface can broadcast";
  }
  return broadcasts;
}

// What the sessions hear when a device comes, changes or goes: its entry in
// DISCOVER as the value, null when it is gone.
Feedback DeviceFeedback(std::string_view protocol, std::string_view id,
                        const config::Json& entry) {
  return {.message = {{"source", protocol}, {"id", id}, {"value", entry}},
          .address = "",
          .event = false};
}

// And when a device reports a changed parameter: by itself (RDMnet), or from
// its queue.
Feedback RdmParameterFeedback(const rdmnet::Answer& answer) {
  return {.message = {{"source", "rdm"},
                      {"id", rdm::ToString(answer.uid)},
                      {"sub_device", answer.sub_device},
                      {"parameter",
                       absl::StrCat(absl::Hex(answer.pid, absl::kZeroPad4))},
                      {"value",
                       absl::BytesToHexString(std::string_view(
                           reinterpret_cast<const char*>(answer.data.data()),
                           answer.data.size()))}},
          .address = "",
          .event = false};
}

// Frees idle frames once a second (DATAPATH.org, idle eviction).
void SweepPeriodically(asio::steady_timer& timer, FramePool& pool) {
  timer.expires_after(absl::ToChronoNanoseconds(kSweepInterval));
  timer.async_wait([&timer, &pool](const asio::error_code& ec) {
    if (ec) return;
    pool.Sweep();
    SweepPeriodically(timer, pool);
  });
}

unsigned ThreadCount() {
  return std::clamp(std::thread::hardware_concurrency(), 2u, 4u);
}

}  // namespace

absl::StatusOr<std::unique_ptr<App>> App::Create(const Options& options) {
  absl::BitGen gen;
  const auto server_id = LoadOrCreateServerId(options.state_dir, gen);
  if (!server_id.ok()) return server_id.status();
  absl::StatusOr<std::unique_ptr<config::ConfigStore>> store =
      config::ConfigStore::Open(options.state_dir / "config.json");
  if (!store.ok()) return store.status();
  absl::StatusOr<std::unique_ptr<LockFile>> locks =
      LockFile::Open(options.state_dir / "locks.json");
  if (!locks.ok()) return locks.status();
  RETURN_IF_ERROR(RegisterSettings(**store, options.cfg_flags));
  absl::StatusOr<config::Json> cfg = (*store)->Get("");
  if (!cfg.ok()) return cfg.status();
  absl::StatusOr<Settings> settings = ReadSettings(*cfg);
  if (!settings.ok()) return settings.status();
  return absl::WrapUnique(new App(*server_id, options, *std::move(store),
                                  *std::move(locks), *std::move(cfg),
                                  *std::move(settings)));
}

App::App(const Uuid& server_id, Options options,
         std::unique_ptr<config::ConfigStore> store,
         std::unique_ptr<LockFile> locks, config::Json cfg, Settings settings)
    : server_id_(server_id),
      options_(std::move(options)),
      store_(std::move(store)),
      locks_(std::move(locks)),
      cfg_(std::move(cfg)),
      settings_(std::move(settings)) {}

App::~App() = default;

config::Json App::RequestRestart() {
  bool api = false;
  for (const config::Json& value : store_->PendingRestart()) {
    api = api || value["api"] == true;
  }
  {
    const absl::MutexLock lock(mutex_);
    restart_requested_ = true;
  }
  return {{"generation", status_.generation() + 1}, {"api_restart", api}};
}

void App::Announce(uint16_t port) {
  const absl::MutexLock lock(announce_mutex_);
  announcement_.port = port;
  announcement_.api_port = api_->port();
  announcement_.address = settings_.bind_address;
  announcement_.outputs = OutputsOf(settings_);
  if (announcer_ != nullptr) {
    announcer_->Update(announcement_);
    return;
  }
  announcer_ = std::make_unique<MdnsAnnouncer>(announcement_);
}

std::optional<App::Outcome> App::RequestWithin(absl::Duration time) {
  const absl::Condition requested(
      +[](App* app) ABSL_EXCLUSIVE_LOCKS_REQUIRED(app->mutex_) {
        return app->stopped_ || app->restart_requested_;
      },
      this);
  const absl::MutexLock lock(mutex_);
  if (!mutex_.AwaitWithTimeout(requested, time)) return std::nullopt;
  if (stopped_) return Outcome::kStop;
  restart_requested_ = false;
  return Outcome::kRestart;
}

App::Outcome App::WaitForStopOrRestart(
    const absl::StatusOr<std::vector<Ipv4Interface>>& interfaces) {
  while (true) {
    if (const auto request = RequestWithin(options_.interfaces_check)) {
      return *request;
    }
    const absl::StatusOr<std::vector<Ipv4Interface>> now =
        options_.interfaces();
    if (now.ok() != interfaces.ok() || (now.ok() && *now != *interfaces)) {
      LOG(INFO) << "the network interfaces changed";
      return Outcome::kAgain;
    }
  }
}

absl::Status App::EnsureApi(const ApiServer::Options& options) {
  if (api_ != nullptr && options.port == api_options_.port &&
      options.bind_address == api_options_.bind_address &&
      options.max_event_streams == api_options_.max_event_streams) {
    return absl::OkStatus();
  }
  {
    const absl::MutexLock lock(announce_mutex_);
    announcer_.reset();  // lives as long as the API
  }
  api_.reset();  // its clients reconnect
  absl::StatusOr<std::unique_ptr<ApiServer>> api = ApiServer::Start(
      options, {.cfg = *store_, .state = state_, .info = info_});
  if (!api.ok()) return api.status();
  api_ = *std::move(api);
  api_options_ = options;
  return absl::OkStatus();
}

absl::Status App::Run(std::stop_token stop) {
  const FineTimers fine_timers;  // the outputs' 44 Hz needs them
  const std::stop_callback on_stop(stop, [this] {
    const absl::MutexLock lock(mutex_);
    stopped_ = true;
  });
  RETURN_IF_ERROR(
      RegisterProcessInfo(info_, server_id_, *store_, status_, metrics_));
  {
    // Read before the lock: the store's listeners take it under the store's.
    std::string name = store_->Get("/server/name").value().get<std::string>();
    const absl::MutexLock lock(announce_mutex_);
    announcement_ = {.name = std::move(name),
                     .id = server_id_.ToString(),
                     .version = absl::StrJoin(wsc::kVersion, "."),
                     .outputs = {},
                     .port = 0,
                     .api_port = 0,
                     .address = ""};
  }
  // A name change announces the new name right away (D-29); the ports and
  // the address change with a generation.
  const int renames =
      store_->OnChange([this](const config::ConfigStore::Change& change) {
        const auto name = change.patch.find("name");
        if (change.path != "/server" || name == change.patch.end() ||
            !name->is_string()) {
          return;
        }
        const absl::MutexLock lock(announce_mutex_);
        announcement_.name = name->get<std::string>();
        if (announcer_ != nullptr) announcer_->Update(announcement_);
      });

  // Starts a generation from `cfg`, an effective cfg tree.
  const auto run_from = [this](config::Json cfg) -> absl::StatusOr<Outcome> {
    absl::StatusOr<Settings> settings = ReadSettings(cfg);
    if (!settings.ok()) return settings.status();
    cfg_ = std::move(cfg);
    settings_ = *std::move(settings);
    return RunGeneration();
  };
  // The settings asked for, and the last ones that worked. Nothing has
  // worked yet at first: then the defaults and the command line, without the
  // saved values, so a bad saved value cannot lock out.
  config::Json wanted = cfg_;
  config::Json last_good =
      store_->Get("", config::ConfigStore::Layer::kDefaults).value();
  last_good.merge_patch(
      store_->Get("", config::ConfigStore::Layer::kFlags).value());
  // At boot an address or a port may come late.
  const absl::Time boot_ends = absl::Now() + options_.start_retry;
  absl::Status result = absl::OkStatus();
  absl::Status failure = absl::OkStatus();  // reported already
  while (true) {
    absl::StatusOr<Outcome> outcome = run_from(wanted);
    const bool worked = status_.generation() > 0;
    const bool booting = !worked && absl::Now() < boot_ends;
    if (!outcome.ok() && !booting) {
      if (outcome.status() != failure) {
        failure = outcome.status();
        LOG(ERROR) << "the settings cannot start: " << failure;
        status_.Failed(failure);
      }
      if (last_good != wanted) {
        LOG(WARNING) << "starting the last settings that worked (at first: "
                        "the defaults and the command line)";
        fallback_ = true;
        outcome = run_from(last_good);
        fallback_ = false;
      }
    }
    if (outcome.ok()) {
      last_good = cfg_;
      failure = absl::OkStatus();
    } else if (worked || booting) {
      // What worked once works again when what it needs is back.
      LOG_EVERY_N_SEC(WARNING, 10)
          << "cannot start yet, trying again every second: "
          << outcome.status();
      outcome = RequestWithin(absl::Seconds(1)).value_or(Outcome::kAgain);
    } else {
      result = outcome.status();
      break;
    }
    if (*outcome == Outcome::kStop) break;
    // Otherwise changes that wait for a restart wait on.
    if (*outcome == Outcome::kRestart) wanted = store_->Get("").value();
    LOG_IF(INFO, failure.ok()) << "restarting";
  }
  store_->RemoveOnChange(renames);
  {
    const absl::MutexLock lock(announce_mutex_);
    announcer_.reset();
  }
  api_.reset();
  WsServer::ShutdownLibrary();
  LOG(INFO) << "wsc-server stopped";
  return result;
}

absl::StatusOr<App::Outcome> App::RunGeneration() {
  if (status_.generation() > 0) metrics_.Restarted();
  metrics_.SetStreamLimit(
      static_cast<size_t>(settings_.limits.stream_counters));
  // Declaration order is teardown order in reverse: the threads are joined
  // before the components their posted work refers to are destroyed.
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  const SystemClock clock;
  FramePool pool(clock,
                 {.exhausted = &metrics_.At({"frame_pool", "exhausted"})});
  Router router;
  // A change starts the next generation (WaitForStopOrRestart()).
  const absl::StatusOr<std::vector<Ipv4Interface>> interfaces =
      options_.interfaces();
  const std::optional<LocalNetworks> networks = NetworksOf(interfaces);
  const LocalNetworks* const networks_seen = networks ? &*networks : nullptr;

  // sACN multicast on every interface, as Art-Net broadcasts on each.
  std::vector<std::array<uint8_t, 4>> multicast_interfaces;
  if (interfaces.ok()) {
    for (const Ipv4Interface& iface : *interfaces) {
      multicast_interfaces.push_back(iface.address);
    }
  }
  absl::StatusOr<std::unique_ptr<UdpSender>> udp =
      UdpSender::Create(io, multicast_interfaces);
  if (!udp.ok()) return udp.status();
  FeedbackRouter feedback(
      io.get_executor(), clock, settings_.feedback_routes,
      {.events = static_cast<size_t>(settings_.limits.feedback_events),
       .params = static_cast<size_t>(settings_.limits.feedback_params),
       .queued = settings_.limits.feedback_queue},
      metrics_);
  // The devices behind each protocol (F-53). A TD address narrows a DISCOVER
  // where the protocol has devices with such an address.
  const auto publishes = [&feedback](std::string_view protocol) {
    return
        [&feedback, protocol](std::string_view id, const config::Json& entry) {
          feedback.Publish(DeviceFeedback(protocol, id, entry));
        };
  };
  DeviceTable artnet_devices("artnet", {wsc::AddrType::kIpv4},
                             publishes("artnet"));
  DeviceTable dmx512_devices("dmx512",
                             {wsc::AddrType::kUsb, wsc::AddrType::kSerial},
                             publishes("dmx512"));
  DeviceTable midi_devices("midi", {wsc::AddrType::kSerial}, publishes("midi"));
  DeviceTable osc_devices("osc", {}, publishes("osc"));
  DeviceTable sacn_devices("sacn", {wsc::AddrType::kIpv4}, publishes("sacn"));

  const Uuid sacn_cid = SacnCid(server_id_, "default");
  SacnConfig sacn_config{.cid = sacn_cid};
  sacn_config.stream.merge.arbitration = settings_.sacn_arbitration;
  sacn_config.stream.loss_action = settings_.sacn_loss_action;
  sacn_config.stream.ranges = settings_.sacn_ranges;
  sacn_config.stream.locks = &locks_->locks();
  sacn_config.max_streams = static_cast<size_t>(settings_.limits.streams);
  SacnAdapter sacn(
      io.get_executor(), clock, std::move(sacn_config), **udp, metrics_,
      {.enabled = true, .networks = networks_seen, .devices = &sacn_devices});
  RETURN_IF_ERROR(router.Register(sacn));

  const std::vector<Ipv4Endpoint> artnet_broadcasts =
      ArtNetBroadcasts(interfaces);
  // Set before the io threads start, which orders it before any read.
  ArtNetListener* artnet_poller = nullptr;
  ArtNetConfig artnet_config{.sync = settings_.artnet_sync,
                             .strict = settings_.artnet_strict,
                             .broadcast = artnet_broadcasts,
                             .on_active = [&artnet_poller](bool active) {
                               if (artnet_poller != nullptr) {
                                 artnet_poller->SetActive(active);
                               }
                             }};
  artnet_config.stream.merge.arbitration = settings_.artnet_arbitration;
  artnet_config.stream.loss_action = settings_.artnet_loss_action;
  artnet_config.stream.ranges = settings_.artnet_ranges;
  artnet_config.stream.locks = &locks_->locks();
  artnet_config.max_streams = static_cast<size_t>(settings_.limits.streams);
  artnet_config.max_nodes = static_cast<size_t>(settings_.limits.artnet_nodes);
  const absl::Duration artnet_poll_interval =
      absl::Milliseconds(settings_.artnet_poll_ms);
  artnet_config.node_timeout = NodeTimeout(artnet_poll_interval);
  artnet_config.devices = &artnet_devices;
  ArtNetAdapter artnet(io.get_executor(), clock, std::move(artnet_config),
                       **udp, metrics_,
                       {.enabled = settings_.artnet_enabled,
                        .networks = networks_seen,
                        .devices = &artnet_devices});
  RETURN_IF_ERROR(router.Register(artnet));
  // Art-Net output works without it, though strict mode then finds no
  // nodes; another program may hold the port.
  // Made below, before the listener starts: it sends through the listener.
  std::optional<RdmAdapter> rdm;
  absl::StatusOr<std::unique_ptr<ArtNetListener>> artnet_listener =
      ArtNetListener::Create(
          io.get_executor(),
          {.poll_to = artnet_broadcasts,
           .poll_interval = artnet_poll_interval,
           .strict = settings_.artnet_strict,
           .always_poll =
               settings_.rdm_enabled ||
               (settings_.artnet_enabled && settings_.discovery_enabled),
           .on_node =
               [&artnet, &rdm](const artnet::Node& node) {
                 artnet.Post([node](ArtNetStreams& streams, absl::Time now) {
                   streams.OnPollReply(node, now);
                 });
                 if (rdm) rdm->OnNode(node);
               },
           .on_tod =
               [&rdm](const std::array<uint8_t, 4>& from,
                      const artnet::TodData& tod) {
                 if (rdm) rdm->OnTodData(from, tod);
               },
           .on_rdm =
               [&rdm](const std::array<uint8_t, 4>& from,
                      const artnet::RdmPacket& packet) {
                 if (rdm) rdm->OnRdm(from, packet);
               }});
  std::optional<usb_dmx::UsbRdm> usb_rdm;
  if (settings_.rdm_enabled) {
    usb_rdm = {.controller = ServerRdmUid(server_id_),
               .on_message =
                   [&rdm](uint32_t port_id, std::vector<uint8_t> message) {
                     if (rdm) rdm->OnUsbRdm(port_id, std::move(message));
                   },
               .on_devices =
                   [&rdm](uint32_t port_id, std::vector<rdm::Uid> devices) {
                     if (rdm) rdm->OnUsbDevices(port_id, std::move(devices));
                   }};
  }
  // The composition root of USB DMX: the OS backend meets the logic here
  // (D-33).
  const std::unique_ptr<usb_dmx::DeviceScanner> scanner =
      usb_dmx::MakeDeviceScanner();
  const std::unique_ptr<usb_dmx::SerialPortOpener> opener =
      usb_dmx::MakeSerialPortOpener();
  usb_dmx::UsbDmxService usb_dmx(io.get_executor(), *scanner, *opener,
                                 settings_.usb_dmx, absl::Seconds(1),
                                 std::move(usb_rdm));
  absl::StatusOr<std::unique_ptr<rdmnet::Link>> rdmnet =
      absl::UnavailableError("RDM is off");
  if (settings_.rdm_enabled) {
    rdmnet = rdmnet::Link::Create(
        io.get_executor(),
        {.cid = server_id_,
         .uid = ServerRdmUid(server_id_),
         .scope = settings_.rdmnet_scope,
         .label = store_->Get("/server/name").value().get<std::string>(),
         .version = std::string(Version())},
        settings_.rdmnet_broker,
        {.services = static_cast<size_t>(settings_.limits.mdns_services),
         .commands = static_cast<size_t>(settings_.limits.rdmnet_commands)},
        {.on_broker =
             [&rdm](const std::optional<rdmnet::BrokerAddress>& broker) {
               if (rdm) rdm->OnRdmnetBroker(broker);
             },
         .on_devices =
             [&rdm](std::set<rdm::Uid> devices) {
               if (rdm) rdm->OnRdmnetDevices(std::move(devices));
             },
         .on_answer =
             [&rdm](rdmnet::Answer answer) {
               if (rdm) rdm->OnRdmnetAnswer(std::move(answer));
             },
         .on_no_answer =
             [&rdm](uint32_t id) {
               if (rdm) rdm->OnRdmnetNoAnswer(id);
             }});
    if (!rdmnet.ok()) LOG(WARNING) << "no RDMnet: " << rdmnet.status();
  }
  const bool listening = artnet_listener.ok();
  DatagramSender& rdm_sender =
      listening ? static_cast<DatagramSender&>(**artnet_listener) : **udp;
  RdmAdapter& rdm_output = rdm.emplace(
      io.get_executor(), clock,
      RdmConfig{
          .enabled = settings_.rdm_enabled,
          .server = ServerRdmUid(server_id_),
          .artnet = listening,
          .excluded = settings_.rdm_excluded,
          .max_devices = static_cast<size_t>(settings_.limits.rdm_devices),
          .on_change =
              [&feedback](const RdmDevice& device, bool present) {
                const config::Json entry = RdmDeviceJson(device);
                feedback.Publish(DeviceFeedback(
                    "rdm", entry["id"].get_ref<const std::string&>(),
                    present ? entry : config::Json()));
              },
          .on_parameter =
              [&feedback](const rdmnet::Answer& answer) {
                feedback.Publish(RdmParameterFeedback(answer));
              }},
      rdm_sender, usb_dmx, rdmnet.ok() ? rdmnet->get() : nullptr, metrics_);
  RETURN_IF_ERROR(router.Register(rdm_output));
  if (settings_.rdm_enabled && !listening) {
    LOG(WARNING) << "no RDM through Art-Net: it needs the Art-Net port";
  }
  if (artnet_listener.ok()) {
    (*artnet_listener)->Start();
    artnet_poller = artnet_listener->get();
    LOG(INFO) << "Art-Net on UDP port " << (*artnet_listener)->port()
              << (settings_.artnet_strict ? ", strict" : "");
  } else {
    LOG(WARNING) << "not listening for Art-Net: " << artnet_listener.status();
  }

  usb_dmx.Start([&dmx512_devices](const usb_dmx::DeviceTable& table) {
    dmx512_devices.Replace(UsbDmxDevices(table));
  });
  UniverseStreamConfig dmx512_config;
  dmx512_config.ranges = settings_.dmx512_ranges;
  dmx512_config.locks = &locks_->locks();
  Dmx512Adapter dmx512(io.get_executor(), clock, std::move(dmx512_config),
                       usb_dmx, metrics_, {.devices = &dmx512_devices});
  RETURN_IF_ERROR(router.Register(dmx512));
  OscAdapter osc(
      io.get_executor(), clock,
      {.map = settings_.osc_map,
       .max_streams = static_cast<size_t>(settings_.limits.streams)},
      **udp, metrics_,
      {.enabled = true, .networks = networks_seen, .devices = &osc_devices});
  RETURN_IF_ERROR(router.Register(osc));
  MidiPorts midi_ports(
      settings_.midi_ports, settings_.midi_inputs,
      [this, &feedback](uint8_t port, std::span<const uint8_t> message) {
        if (const std::optional<midi::Event> event = midi::Decode(message)) {
          feedback.Publish(MidiToWsc(port, *event, settings_.midi_map));
        }
      },
      /*identify=*/settings_.discovery_enabled);
  midi_ports.Start(&MakeMidiSystem, [&midi_ports, &midi_devices] {
    midi_devices.Replace(
        MidiDevices(midi_ports.Outputs(), midi_ports.Inputs()));
  });
  MidiAdapter midi(io.get_executor(), clock, {.map = settings_.midi_map},
                   midi_ports, metrics_, {.devices = &midi_devices});
  RETURN_IF_ERROR(router.Register(midi));

  std::optional<WscLink> next_hop;
  if (!settings_.wsc_next.empty()) {
    next_hop.emplace(io.get_executor(), clock,
                     WscLink::Options{.url = settings_.wsc_next,
                                      .self = server_id_.ToString(),
                                      .silence = absl::Seconds(
                                          settings_.limits.next_hop_silence_s)},
                     metrics_);
    router.SetNextHop(*next_hop);
    LOG(INFO) << "next hop: " << settings_.wsc_next;
  }

  std::optional<PeerDirectory> peers;
  if (settings_.wsc_find_peers || !settings_.wsc_peers.empty()) {
    peers.emplace(
        io.get_executor(), clock,
        PeerDirectory::Options{
            .self = server_id_.ToString(),
            .listed = settings_.wsc_peers,
            .find = settings_.wsc_find_peers,
            .max_found = static_cast<size_t>(settings_.limits.mdns_services),
            .silence = absl::Seconds(settings_.limits.next_hop_silence_s)},
        metrics_);
    router.SetPeers(*peers);
  }

  std::unique_ptr<SacnInput> sacn_input;
  if (!settings_.sacn_input.empty()) {
    absl::StatusOr<std::unique_ptr<SacnInput>> input = SacnInput::Create(
        io.get_executor(), clock,
        {.routes = settings_.sacn_input,
         .interface_address = settings_.sacn_input_interface,
         .port = e131::kPort,
         .own_cids = {sacn_cid},
         .max_sources = static_cast<size_t>(settings_.limits.sacn_sources)},
        router, pool);
    if (!input.ok()) return input.status();
    sacn_input = *std::move(input);
    sacn_input->Start();
    LOG(INFO) << "sACN input on UDP port " << sacn_input->port() << ", "
              << settings_.sacn_input.size() << " route(s)";
  }

  std::unique_ptr<OscInput> osc_input;
  if (settings_.osc_input_port != 0) {
    absl::StatusOr<std::unique_ptr<OscInput>> input = OscInput::Create(
        io.get_executor(), settings_.osc_input_port, settings_.osc_map,
        static_cast<size_t>(settings_.limits.osc_path_bytes),
        [&feedback](Feedback message) {
          feedback.Publish(std::move(message));
        });
    if (!input.ok()) return input.status();
    osc_input = *std::move(input);
    osc_input->Start();
    LOG(INFO) << "OSC input on UDP port " << osc_input->port();
  }

  // After the sACN input: where a socket cannot bind to a group, the port's
  // unicast is the input's (SacnDiscovery::Create()).
  std::unique_ptr<SacnDiscovery> sacn_discovery;
  std::optional<OscDevices> osc_finder;
  std::optional<MdnsBrowser> osc_browser;
  if (settings_.discovery_enabled) {
    absl::StatusOr<std::unique_ptr<SacnDiscovery>> discovery =
        SacnDiscovery::Create(io.get_executor(), clock,
                              {.interfaces = multicast_interfaces,
                               .max_sources = static_cast<size_t>(
                                   settings_.limits.sacn_discovered),
                               .own_cid = sacn_cid},
                              sacn_devices);
    if (discovery.ok()) {
      sacn_discovery = *std::move(discovery);
      sacn_discovery->Start();
    } else {
      LOG(WARNING) << "sACN sources are not listed: " << discovery.status();
    }
    osc_finder.emplace(osc_devices, absl::Seconds(settings_.osc_refresh_s),
                       absl::Milliseconds(settings_.osc_timeout_ms));
    osc_browser.emplace(
        std::vector<std::string>(OscDevices::kServiceTypes.begin(),
                                 OscDevices::kServiceTypes.end()),
        static_cast<size_t>(settings_.limits.mdns_services),
        [&osc_finder](const std::vector<MdnsService>& services) {
          osc_finder->OnServices(services);
        });
  }

  asio::steady_timer sweep(io);
  SweepPeriodically(sweep, pool);

  locks_->locks().Pause(false);
  std::vector<std::jthread> threads;
  threads.reserve(ThreadCount());
  for (unsigned i = 0; i < ThreadCount(); ++i) {
    threads.emplace_back([&io] { io.run(); });
  }
  // Stops the threads on every return path below.
  const auto stop_threads = [&] {
    work.reset();
    io.stop();
    threads.clear();  // joins
    // Run what stop() left queued while the components exist: the last
    // work of a closed session releases it, and its destructor calls the
    // Router and the adapters. Dropped with the io_context instead, it
    // would run after them.
    io.restart();
    io.poll();
  };

  absl::StatusOr<std::unique_ptr<WsServer>> ws = WsServer::Create(
      {.port = settings_.port,
       .bind_address = settings_.bind_address,
       .max_connections = settings_.limits.connections,
       .idle_timeout = absl::Seconds(settings_.limits.idle_s)},
      io.get_executor(),
      [&router, &feedback,
       self = server_id_.ToString()](const SessionOrigin& origin) {
        return std::make_unique<FeedbackSession>(
            std::make_unique<RoutedSession>(router, origin, self), feedback,
            origin.peer);
      },
      pool, clock);
  if (!ws.ok()) {
    stop_threads();
    return ws.status();
  }

  const auto remove_info = [this] {
    for (const std::string_view path : kGenerationInfoPaths) {
      info_.Unregister(path);  // waits for reads in progress
    }
    for (const std::string_view output : {"sacn", "artnet", "dmx512"}) {
      state_.Unregister(absl::StrCat("/outputs/", output, "/locks"));
    }
  };
  const auto with = [](auto& adapter) {
    return [&adapter](auto use) { adapter.WithStreams(std::move(use)); };
  };
  absl::Status started =
      RegisterLocks(state_, "sacn", locks_->locks(), with(sacn));
  if (started.ok()) {
    started = RegisterLocks(state_, "artnet", locks_->locks(), with(artnet));
  }
  if (started.ok()) {
    started = RegisterLocks(state_, "dmx512", locks_->locks(), with(dmx512));
  }
  if (started.ok()) {
    started = RegisterGenerationInfo(
        info_, {.ws = **ws,
                .usb_dmx = usb_dmx,
                .midi = midi_ports,
                .rdm = rdm_output,
                .artnet_devices = artnet_devices,
                .dmx512_devices = dmx512_devices,
                .midi_devices = midi_devices,
                .osc_devices = osc_devices,
                .sacn_devices = sacn_devices,
                .clock = clock,
                .artnet_broadcast = artnet_broadcasts,
                .placement = {.id = server_id_.ToString(),
                              .port = (*ws)->port(),
                              .outputs = OutputsOf(settings_),
                              .networks = networks.value_or(LocalNetworks({})),
                              .dongles = {}},
                .peers = peers ? &*peers : nullptr});
  }
  if (started.ok()) {
    started = EnsureApi({.port = settings_.api_port,
                         .bind_address = settings_.bind_address,
                         .max_event_streams = settings_.max_event_streams,
                         .server_id = server_id_.ToString(),
                         .restart = [this] { return RequestRestart(); }});
  }
  if (!started.ok()) {
    remove_info();
    ws->reset();
    stop_threads();
    return started;
  }
  Announce((*ws)->port());
  if (peers) peers->Start();

  store_->SetRunning(cfg_);
  status_.Started(status_.generation() + 1, (*ws)->port(), api_->port(),
                  !fallback_);
  LOG(INFO) << "wsc-server " << Version() << " \""
            << store_->Get("/server/name").value().get<std::string>() << "\" "
            << server_id_.ToString() << " generation " << status_.generation()
            << " running, WebSocket on port " << (*ws)->port()
            << " /ws, JSON API on port " << api_->port() << " /api/v1";
  const Outcome outcome = WaitForStopOrRestart(interfaces);
  locks_->locks().Pause(true);
  remove_info();
  ws->reset();  // closes the connections first
  stop_threads();
  return outcome;
}

}  // namespace wsc_server

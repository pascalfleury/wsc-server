#include "src/app/app.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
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

#include "absl/cleanup/cleanup.h"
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
#include "src/outputs/device_table.h"
#include "src/outputs/dmx512/dmx512_adapter.h"
#include "src/outputs/local_networks.h"
#include "src/outputs/midi/midi_adapter.h"
#include "src/outputs/network_interfaces.h"
#include "src/outputs/osc/osc_adapter.h"
#include "src/outputs/osc/osc_devices.h"
#include "src/outputs/rdm/artnet_rdm.h"
#include "src/outputs/rdm/rdm_adapter.h"
#include "src/outputs/rdm/rdm_port.h"
#include "src/outputs/rdm/rdm_query.h"
#include "src/outputs/rdm/rdmnet_rdm.h"
#include "src/outputs/rdm/usb_rdm.h"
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

// The outputs that are on, sorted, as the TXT record and /info/placement
// list them.
std::vector<std::string> OutputsOf(const Settings& settings) {
  std::vector<std::string> outputs;
  if (settings.artnet_enabled) outputs.emplace_back("artnet");
  for (const char* output : {"dmx512", "midi", "osc"}) {
    outputs.emplace_back(output);
  }
  if (settings.rdm_enabled) outputs.emplace_back("rdm");
  if (settings.sacn_enabled) outputs.emplace_back("sacn");
  return outputs;
}

// The directed broadcast address of each interface, on the Art-Net port:
// Art-Net must not use 255.255.255.255.
std::vector<Ipv4Endpoint> ArtNetBroadcasts(
    const std::vector<Ipv4Interface>& interfaces) {
  std::vector<Ipv4Endpoint> broadcasts;
  broadcasts.reserve(interfaces.size());
  for (const Ipv4Interface& iface : interfaces) {
    broadcasts.push_back(
        {.address = DirectedBroadcast(iface), .port = artnet::kPort});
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
      config::ConfigStore::Open(options.state_dir / "config.json",
                                RenamedSettings());
  if (!store.ok()) return store.status();
  absl::StatusOr<std::unique_ptr<LockFile>> locks =
      LockFile::Open(options.state_dir / "locks.json");
  if (!locks.ok()) return locks.status();
  auto live = std::make_unique<LiveSettings>();
  RETURN_IF_ERROR(RegisterSettings(**store, options.cfg_flags, *live));
  absl::StatusOr<config::Json> cfg = (*store)->Get("");
  if (!cfg.ok()) return cfg.status();
  absl::StatusOr<Settings> settings = ReadSettings(*cfg);
  if (!settings.ok()) return settings.status();
  return absl::WrapUnique(new App(*server_id, options, std::move(live),
                                  *std::move(store), *std::move(locks),
                                  *std::move(cfg), *std::move(settings)));
}

App::App(const Uuid& server_id, Options options,
         std::unique_ptr<LiveSettings> live,
         std::unique_ptr<config::ConfigStore> store,
         std::unique_ptr<LockFile> locks, config::Json cfg, Settings settings)
    : server_id_(server_id),
      options_(std::move(options)),
      live_(std::move(live)),
      store_(std::move(store)),
      locks_(std::move(locks)),
      cfg_(std::move(cfg)),
      settings_(std::move(settings)),
      network_(options_.interfaces) {
  locks_->OnChange([this] { status_.StateChanged(); });
}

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

bool App::RefreshNetwork() { return network_.Refresh(live_->interfaces.Get()); }

App::Outcome App::WaitForStopOrRestart() {
  while (true) {
    if (const auto request = RequestWithin(options_.interfaces_check)) {
      return *request;
    }
    // It may have brought what the settings asked for need.
    if (RefreshNetwork() && fallback_) return Outcome::kAgain;
  }
}

absl::Status App::EnsureApi(const ApiServer::Options& options) {
  if (api_ != nullptr && options.port == api_options_.port &&
      options.bind_address == api_options_.bind_address &&
      options.max_event_streams == api_options_.max_event_streams &&
      options.host_names == api_options_.host_names) {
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
  RETURN_IF_ERROR(RegisterProcessInfo(info_, server_id_, live_->name, *store_,
                                      status_, metrics_, network_));
  {
    const absl::MutexLock lock(announce_mutex_);
    announcement_ = {.name = live_->name.Get(),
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
        if (change.path != "/server") return;
        std::string name = live_->name.Get();
        const absl::MutexLock lock(announce_mutex_);
        if (name == announcement_.name) return;
        announcement_.name = std::move(name);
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
  const auto boot_ends = std::chrono::steady_clock::now() +
                         absl::ToChronoNanoseconds(options_.start_retry);
  absl::Status result = absl::OkStatus();
  absl::Status failure = absl::OkStatus();  // reported already
  while (true) {
    absl::StatusOr<Outcome> outcome = run_from(wanted);
    const bool worked = status_.generation() > 0;
    const bool booting =
        !worked && std::chrono::steady_clock::now() < boot_ends;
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
  metrics_.SetStreamLimit(live_->stream_counters);
  // Declaration order is teardown order in reverse: the threads are joined
  // before the components their posted work refers to are destroyed.
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  const SystemClock clock;
  FramePool pool(clock,
                 {.exhausted = &metrics_.At({"frame_pool", "exhausted"})});
  Router router;
  RefreshNetwork();
  const std::shared_ptr<const NetworkInterfaces::Current> network =
      network_.current();
  absl::StatusOr<std::unique_ptr<UdpSender>> udp =
      UdpSender::Create(io, network->multicast);
  if (!udp.ok()) return udp.status();
  // What uses the network follows its changes, for as long as it lives.
  const NetworkInterfaces::Follower udp_follows =
      network_.Follow([&udp](const NetworkInterfaces::Current& now) {
        (*udp)->SetMulticastInterfaces(now.multicast);
      });
  FeedbackRouter feedback(io.get_executor(), clock, settings_.feedback_routes,
                          {.events = live_->feedback_events,
                           .params = live_->feedback_params,
                           .queued = live_->feedback_queue},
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
  sacn_config.stream.policy = [this](uint16_t universe) {
    return live_->sacn_universes.Of(universe);
  };
  sacn_config.stream.merge.arbitration = settings_.sacn_arbitration;
  sacn_config.stream.merge.max_sources = live_->universe_sources;
  sacn_config.send_as = settings_.sacn_send_as;
  sacn_config.stream.loss_action = settings_.sacn_loss_action;
  sacn_config.stream.ranges = settings_.sacn_ranges;
  sacn_config.stream.locks = &locks_->locks();
  sacn_config.stream.on_held = [this] { status_.StateChanged(); };
  sacn_config.max_streams = live_->streams;
  SacnAdapter sacn(io.get_executor(), clock, std::move(sacn_config), **udp,
                   metrics_,
                   {.enabled = settings_.sacn_enabled,
                    .networks = &network_,
                    .devices = &sacn_devices});
  RETURN_IF_ERROR(router.Register(sacn));

  const std::vector<Ipv4Endpoint> artnet_broadcasts =
      ArtNetBroadcasts(network->interfaces);
  // Art-Net output works without it, though strict mode then finds no
  // nodes; another program may hold the port.
  const bool artnet_rdm_on =
      settings_.rdm_enabled && settings_.artnet_enabled && settings_.artnet_rdm;
  absl::StatusOr<std::unique_ptr<ArtNetListener>> artnet_listener =
      ArtNetListener::Create(
          io.get_executor(),
          {.poll_to = artnet_broadcasts,
           .poll_interval = live_->artnet_poll,
           .strict = settings_.artnet_strict,
           .always_poll = artnet_rdm_on || (settings_.artnet_enabled &&
                                            settings_.discovery_enabled)});
  const bool listening = artnet_listener.ok();
  const NetworkInterfaces::Follower listener_follows = network_.Follow(
      [&artnet_listener, listening](const NetworkInterfaces::Current& now) {
        if (listening) {
          (*artnet_listener)->SetPollTo(ArtNetBroadcasts(now.interfaces));
        }
      });
  ArtNetConfig artnet_config{
      .sync = settings_.artnet_sync,
      .strict = settings_.artnet_strict,
      .broadcast = artnet_broadcasts,
      .on_active = [&artnet_listener, listening](bool active) {
        if (listening) {
          (*artnet_listener)->SetActive(active);
        }
      }};
  artnet_config.stream.policy = [this](uint16_t universe) {
    return live_->artnet_universes.Of(universe);
  };
  artnet_config.stream.merge.arbitration = settings_.artnet_arbitration;
  artnet_config.stream.merge.max_sources = live_->universe_sources;
  artnet_config.send_as = settings_.artnet_send_as;
  artnet_config.stream.loss_action = settings_.artnet_loss_action;
  artnet_config.stream.ranges = settings_.artnet_ranges;
  artnet_config.stream.locks = &locks_->locks();
  artnet_config.stream.on_held = [this] { status_.StateChanged(); };
  artnet_config.max_streams = live_->streams;
  artnet_config.max_nodes = live_->artnet_nodes;
  artnet_config.poll_interval = live_->artnet_poll;
  artnet_config.devices = &artnet_devices;
  ArtNetAdapter artnet(io.get_executor(), clock, std::move(artnet_config),
                       **udp, metrics_,
                       {.enabled = settings_.artnet_enabled,
                        .networks = &network_,
                        .devices = &artnet_devices});
  const NetworkInterfaces::Follower artnet_follows =
      network_.Follow([&artnet](const NetworkInterfaces::Current& now) {
        artnet.Post([to = ArtNetBroadcasts(now.interfaces)](
                        ArtNetStreams& streams, absl::Time) mutable {
          streams.SetBroadcast(std::move(to));
        });
      });
  RETURN_IF_ERROR(router.Register(artnet));
  // The composition root of USB DMX: the OS backend meets the logic here
  // (D-33).
  const std::unique_ptr<usb_dmx::DeviceScanner> scanner =
      usb_dmx::MakeDeviceScanner();
  const std::unique_ptr<usb_dmx::SerialPortOpener> opener =
      usb_dmx::MakeSerialPortOpener();
  usb_dmx::UsbDmxService usb_dmx(*scanner, *opener, settings_.usb_dmx);

  RdmAdapter rdm(io.get_executor(), clock,
                 {.enabled = settings_.rdm_enabled,
                  .server = ServerRdmUid(server_id_),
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
                 metrics_);
  RETURN_IF_ERROR(router.Register(rdm));
  std::optional<ArtNetRdm> artnet_rdm;
  std::optional<UsbRdm> usb_rdm;
  absl::StatusOr<std::unique_ptr<rdmnet::Link>> rdmnet =
      absl::UnavailableError("RDM is off");
  std::optional<RdmnetRdm> rdmnet_rdm;
  ArtNetListenerEvents artnet_events;
  std::optional<usb_dmx::RdmListener> usb_events;
  if (settings_.rdm_enabled) {
    if (artnet_rdm_on && listening) {
      artnet_rdm.emplace(rdm, **artnet_listener, settings_.rdm_excluded,
                         live_->rdm_devices, metrics_);
      artnet_events.on_tod = [&artnet_rdm](const auto& from, const auto& tod) {
        artnet_rdm->OnTodData(from, tod);
      };
      artnet_events.on_rdm = [&artnet_rdm](const auto& from,
                                           const auto& packet) {
        artnet_rdm->OnRdm(from, packet);
      };
    } else if (artnet_rdm_on) {
      LOG(WARNING) << "no RDM through Art-Net: it needs the Art-Net port";
    }
    usb_rdm.emplace(rdm, usb_dmx, metrics_);
    usb_events = {
        .controller = rdm.uid(),
        .on_message =
            [&usb_rdm](uint32_t port_id, std::vector<uint8_t> message) {
              usb_rdm->OnRdm(port_id, std::move(message));
            },
        .on_devices =
            [&usb_rdm](uint32_t port_id, const usb_dmx::UsbId& id,
                       std::vector<rdm::Uid> devices) {
              usb_rdm->OnDevices(port_id, id, std::move(devices));
            }};
    rdmnet = rdmnet::Link::Create(
        io.get_executor(),
        {.cid = server_id_,
         .uid = rdm.uid(),
         .scope = settings_.rdmnet_scope,
         .label = live_->name.Get(),
         .version = std::string(Version())},
        settings_.rdmnet_broker,
        {.services = live_->mdns_services, .commands = live_->rdmnet_commands});
    if (rdmnet.ok()) {
      rdmnet_rdm.emplace(rdm, **rdmnet, live_->rdm_devices);
      (*rdmnet)->Start(rdmnet_rdm->Events());
    } else {
      LOG(WARNING) << "no RDMnet: " << rdmnet.status();
    }
  }
  if (listening) {
    artnet_events.on_node = [&artnet, &artnet_rdm](const artnet::Node& node) {
      artnet.Post([node](ArtNetStreams& streams, absl::Time now) {
        streams.OnPollReply(node, now);
      });
      if (artnet_rdm) artnet_rdm->OnNode(node);
    };
    (*artnet_listener)->Start(std::move(artnet_events));
    LOG(INFO) << "Art-Net on UDP port " << (*artnet_listener)->port()
              << (settings_.artnet_strict ? ", strict" : "");
  } else {
    LOG(WARNING) << "not listening for Art-Net: " << artnet_listener.status();
  }

  usb_dmx.Start(
      [&dmx512_devices](const usb_dmx::DeviceList& table) {
        dmx512_devices.Replace(UsbDmxDevices(table));
      },
      std::move(usb_events));
  // Before what its callbacks use goes.
  const absl::Cleanup stop_usb_dmx = [&usb_dmx] { usb_dmx.Stop(); };
  UniverseStreamConfig dmx512_config;
  dmx512_config.policy = [this](uint16_t universe) {
    return live_->dmx512_universes.Of(universe);
  };
  dmx512_config.merge.max_sources = live_->universe_sources;
  dmx512_config.ranges = settings_.dmx512_ranges;
  dmx512_config.locks = &locks_->locks();
  dmx512_config.on_held = [this] { status_.StateChanged(); };
  Dmx512Adapter dmx512(io.get_executor(), clock, std::move(dmx512_config),
                       usb_dmx, metrics_, {.devices = &dmx512_devices});
  RETURN_IF_ERROR(router.Register(dmx512));
  OscAdapter osc(
      io.get_executor(), clock,
      {.map = settings_.osc_map,
       .rates = {.min_send_interval = live_->osc_max_rate,
                 .keepalive_interval = live_->osc_min_rate},
       .max_streams = live_->streams},
      **udp, metrics_,
      {.enabled = true, .networks = &network_, .devices = &osc_devices});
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
  MidiAdapter midi(io.get_executor(), clock,
                   {.map = settings_.midi_map,
                    .rates = {.min_send_interval = live_->midi_max_rate,
                              .keepalive_interval = live_->midi_min_rate}},
                   midi_ports, metrics_, {.devices = &midi_devices});
  RETURN_IF_ERROR(router.Register(midi));

  const bool sacn_input_on =
      settings_.sacn_input_enabled && !settings_.sacn_input.empty();
  std::optional<WscLink> next_hop;
  if (!settings_.wsc_next.empty()) {
    next_hop.emplace(io.get_executor(), clock,
                     WscLink::Options{.url = settings_.wsc_next,
                                      .self = server_id_.ToString(),
                                      .silence = live_->next_hop_silence},
                     metrics_);
    router.SetNextHop(*next_hop);
    LOG(INFO) << "next hop: " << settings_.wsc_next;
    // Each route has a session there of its own, so that the next hop merges
    // and loses them one by one.
    LOG_IF(WARNING, sacn_input_on && settings_.sacn_input.size() >=
                                         size_t(live_->connections.Get()))
        << settings_.sacn_input.size()
        << " sACN input routes can need as many connections to the next hop: "
           "raise its /limits/connections above that";
  }

  std::optional<PeerDirectory> peers;
  if (settings_.wsc_find_peers || !settings_.wsc_peers.empty()) {
    peers.emplace(io.get_executor(), clock,
                  PeerDirectory::Options{.self = server_id_.ToString(),
                                         .listed = settings_.wsc_peers,
                                         .find = settings_.wsc_find_peers,
                                         .max_found = live_->mdns_services,
                                         .silence = live_->next_hop_silence},
                  metrics_);
    router.SetPeers(*peers);
  }

  std::unique_ptr<SacnInput> sacn_input;
  NetworkInterfaces::Follower input_follows;
  if (sacn_input_on) {
    absl::StatusOr<std::unique_ptr<SacnInput>> input =
        SacnInput::Create(io.get_executor(), clock,
                          {.routes = settings_.sacn_input,
                           .interfaces = network->multicast,
                           .port = e131::kPort,
                           .own_cids = {sacn_cid},
                           .max_sources = live_->sacn_sources},
                          router, pool);
    if (!input.ok()) return input.status();
    sacn_input = *std::move(input);
    sacn_input->Start();
    input_follows =
        network_.Follow([&sacn_input](const NetworkInterfaces::Current& now) {
          sacn_input->SetInterfaces(now.multicast);
        });
    LOG(INFO) << "sACN input on UDP port " << sacn_input->port() << ", "
              << settings_.sacn_input.size() << " route(s)";
  }

  std::unique_ptr<OscInput> osc_input;
  if (settings_.osc_input_port != 0) {
    absl::StatusOr<std::unique_ptr<OscInput>> input = OscInput::Create(
        io.get_executor(), settings_.osc_input_port, settings_.osc_map,
        live_->osc_path_length, [&feedback](Feedback message) {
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
  NetworkInterfaces::Follower discovery_follows;
  std::optional<OscDevices> osc_finder;
  std::optional<MdnsBrowser> osc_browser;
  if (settings_.discovery_enabled) {
    if (settings_.sacn_input_enabled) {
      absl::StatusOr<std::unique_ptr<SacnDiscovery>> discovery =
          SacnDiscovery::Create(io.get_executor(), clock,
                                {.interfaces = network->multicast,
                                 .max_sources = live_->sacn_discovered,
                                 .own_cid = sacn_cid},
                                sacn_devices);
      if (discovery.ok()) {
        sacn_discovery = *std::move(discovery);
        sacn_discovery->Start();
        discovery_follows = network_.Follow(
            [&sacn_discovery](const NetworkInterfaces::Current& now) {
              sacn_discovery->SetInterfaces(now.multicast);
            });
      } else {
        LOG(WARNING) << "sACN sources are not listed: " << discovery.status();
      }
    }
    osc_finder.emplace(osc_devices, live_->osc_refresh, live_->osc_timeout);
    osc_browser.emplace(
        std::vector<std::string>(OscDevices::kServiceTypes.begin(),
                                 OscDevices::kServiceTypes.end()),
        live_->mdns_services,
        [&osc_finder](const std::vector<MdnsService>& services) {
          osc_finder->OnServices(services);
        });
  }

  asio::steady_timer sweep(io);
  SweepPeriodically(sweep, pool);

  std::vector<std::jthread> threads;
  threads.reserve(ThreadCount());
  for (unsigned i = 0; i < ThreadCount(); ++i) {
    threads.emplace_back([&io] { io.run(); });
  }
  // From here on, every way out tears down in reverse: the locks no longer
  // take a lost session for a lost console, the info and state nodes go, the
  // connections close, and the threads stop.
  const absl::Cleanup stop_threads = [&] {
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
       .max_connections = live_->connections,
       .idle_timeout = live_->idle},
      io.get_executor(),
      [&router, &feedback, &tell_id = live_->keepalive_id,
       self = server_id_.ToString()](const SessionOrigin& origin) {
        return std::make_unique<FeedbackSession>(
            std::make_unique<RoutedSession>(router, origin, self, tell_id),
            feedback, origin.peer);
      },
      pool, clock);
  if (!ws.ok()) return ws.status();
  config::LiveNodes info(info_);
  config::LiveNodes state(state_);
  locks_->locks().Pause(false);
  const absl::Cleanup pause_locks = [this] { locks_->locks().Pause(true); };
  status_.StateChanged();  // no stream is held any more
  RETURN_IF_ERROR(RegisterStateUpdated(state, status_));

  const auto with = [](auto& adapter) {
    return [&adapter](auto use) { adapter.WithStreams(std::move(use)); };
  };
  for (const auto& [name, with_streams] :
       {std::pair<std::string_view, WithStreams>("sacn", with(sacn)),
        {"artnet", with(artnet)},
        {"dmx512", with(dmx512)}}) {
    RETURN_IF_ERROR(RegisterLocks(state, name, locks_->locks(), with_streams));
    RETURN_IF_ERROR(RegisterHeld(state, name, with_streams));
  }
  RETURN_IF_ERROR(RegisterGenerationInfo(
      info, {.ws = **ws,
             .usb_dmx = usb_dmx,
             .midi = midi_ports,
             .rdm = rdm,
             .rdmnet = rdmnet_rdm ? &*rdmnet_rdm : nullptr,
             .artnet_devices = artnet_devices,
             .dmx512_devices = dmx512_devices,
             .midi_devices = midi_devices,
             .osc_devices = osc_devices,
             .sacn_devices = sacn_devices,
             .clock = clock,
             .network = network_,
             .id = server_id_.ToString(),
             .port = (*ws)->port(),
             .outputs = OutputsOf(settings_),
             .peers = peers ? &*peers : nullptr}));
  RETURN_IF_ERROR(EnsureApi({.port = settings_.api_port,
                             .bind_address = settings_.bind_address,
                             .max_event_streams = settings_.max_event_streams,
                             .host_names = settings_.api_hosts,
                             .server_id = server_id_.ToString(),
                             .restart = [this] { return RequestRestart(); },
                             .web_files = options_.web_files}));
  Announce((*ws)->port());
  if (peers) peers->Start();

  store_->SetRunning(cfg_);
  status_.Started(status_.generation() + 1, (*ws)->port(), api_->port(),
                  !fallback_);
  LOG(INFO) << "wsc-server " << Version() << " \"" << live_->name.Get() << "\" "
            << server_id_.ToString() << " generation " << status_.generation()
            << " running, WebSocket on port " << (*ws)->port()
            << " /ws, JSON API on port " << api_->port() << " /api/v1";
  return WaitForStopOrRestart();
}

}  // namespace wsc_server

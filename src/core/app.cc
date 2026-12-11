#include "src/core/app.h"

#include <algorithm>
#include <memory>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

#include "absl/log/log.h"
#include "absl/memory/memory.h"
#include "absl/random/random.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/time/time.h"
#include "libwsc/status_macros.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/ws_server.h"
#include "src/core/identity.h"
#include "src/e131/e131.h"
#include "src/memory/frame_pool.h"
#include "src/outputs/artnet/artnet_adapter.h"
#include "src/outputs/artnet/artnet_listener.h"
#include "src/outputs/artnet/artnet_streams.h"
#include "src/outputs/datagram_sender.h"
#include "src/outputs/dmx512/dmx512_adapter.h"
#include "src/outputs/sacn/sacn_adapter.h"
#include "src/outputs/sacn/sacn_streams.h"
#include "src/outputs/udp_sender.h"
#include "src/platform/net_interfaces.h"
#include "src/routing/routed_session.h"
#include "src/routing/router.h"
#include "src/translators/sacn/sacn_input.h"
#include "src/usb_dmx/backend/backend.h"
#include "src/usb_dmx/usb_dmx_service.h"

namespace wsc_server {
namespace {

constexpr absl::Duration kSweepInterval = absl::Seconds(1);

// The directed broadcast address of each interface, on the Art-Net port:
// Art-Net must not use 255.255.255.255.
std::vector<Ipv4Endpoint> ArtNetBroadcasts() {
  const absl::StatusOr<std::vector<Ipv4Interface>> interfaces =
      ListBroadcastInterfaces();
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
  return absl::WrapUnique(new App(*server_id, options));
}

absl::Status App::Run(std::stop_token stop) {
  // Declaration order is teardown order in reverse: the threads are joined
  // before the components their posted work refers to are destroyed.
  asio::io_context io;
  auto work = asio::make_work_guard(io);
  const SystemClock clock;
  FramePool pool(clock);
  Router router;

  absl::StatusOr<std::unique_ptr<UdpSender>> udp = UdpSender::Create(io);
  if (!udp.ok()) return udp.status();
  const Uuid sacn_cid = SacnCid(server_id_, "default");
  SacnConfig sacn_config{.cid = sacn_cid};
  sacn_config.stream.merge.arbitration = options_.sacn_arbitration;
  sacn_config.stream.loss_action = options_.sacn_loss_action;
  SacnAdapter sacn(io.get_executor(), clock, std::move(sacn_config), **udp);
  RETURN_IF_ERROR(router.Register(sacn));

  const std::vector<Ipv4Endpoint> artnet_broadcasts = ArtNetBroadcasts();
  // Set before the io threads start, which orders it before any read.
  ArtNetListener* artnet_poller = nullptr;
  ArtNetConfig artnet_config{.sync = options_.artnet_sync,
                             .strict = options_.artnet_strict,
                             .broadcast = artnet_broadcasts,
                             .on_active = [&artnet_poller](bool active) {
                               if (artnet_poller != nullptr) {
                                 artnet_poller->SetActive(active);
                               }
                             }};
  artnet_config.stream.merge.arbitration = options_.artnet_arbitration;
  artnet_config.stream.loss_action = options_.artnet_loss_action;
  ArtNetAdapter artnet(io.get_executor(), clock, std::move(artnet_config),
                       **udp);
  RETURN_IF_ERROR(router.Register(artnet));
  // Art-Net output works without it, though strict mode then finds no
  // nodes; another program may hold the port.
  absl::StatusOr<std::unique_ptr<ArtNetListener>> artnet_listener =
      ArtNetListener::Create(
          io.get_executor(),
          {.poll_to = artnet_broadcasts,
           .strict = options_.artnet_strict,
           .on_node = [&artnet](const artnet::Node& node) {
             artnet.Post([node](ArtNetStreams& streams, absl::Time now) {
               streams.OnPollReply(node, now);
             });
           }});
  if (artnet_listener.ok()) {
    (*artnet_listener)->Start();
    artnet_poller = artnet_listener->get();
    LOG(INFO) << "Art-Net on UDP port " << (*artnet_listener)->port()
              << (options_.artnet_strict ? ", strict" : "");
  } else {
    LOG(WARNING) << "not listening for Art-Net: " << artnet_listener.status();
  }

  // The composition root of USB DMX: the OS backend meets the logic here
  // (D-33).
  const std::unique_ptr<usb_dmx::DeviceScanner> scanner =
      usb_dmx::MakeDeviceScanner();
  const std::unique_ptr<usb_dmx::SerialPortOpener> opener =
      usb_dmx::MakeSerialPortOpener();
  usb_dmx::UsbDmxService usb_dmx(io.get_executor(), *scanner, *opener,
                                 options_.usb_dmx);
  usb_dmx.Start();
  Dmx512Adapter dmx512(io.get_executor(), clock, usb_dmx,
                       UniverseStreamConfig{});
  RETURN_IF_ERROR(router.Register(dmx512));

  std::unique_ptr<SacnInput> sacn_input;
  if (!options_.sacn_input.empty()) {
    absl::StatusOr<std::unique_ptr<SacnInput>> input =
        SacnInput::Create(io.get_executor(), clock,
                          {.routes = options_.sacn_input,
                           .interface_address = options_.sacn_input_interface,
                           .port = e131::kPort,
                           .own_cids = {sacn_cid}},
                          router, pool);
    if (!input.ok()) return input.status();
    sacn_input = *std::move(input);
    sacn_input->Start();
    LOG(INFO) << "sACN input on UDP port " << sacn_input->port() << ", "
              << options_.sacn_input.size() << " route(s)";
  }

  asio::steady_timer sweep(io);
  SweepPeriodically(sweep, pool);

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
  };

  absl::StatusOr<std::unique_ptr<WsServer>> ws = WsServer::Create(
      {.port = options_.port, .bind_address = options_.bind_address},
      io.get_executor(),
      [&router] { return std::make_unique<RoutedSession>(router); }, pool,
      clock);
  if (!ws.ok()) {
    stop_threads();
    return ws.status();
  }

  LOG(INFO) << "wsc-server " << server_id_.ToString()
            << " running, WebSocket on port " << (*ws)->port() << " /ws";
  {
    absl::Mutex mutex;
    bool stopped = false;
    const std::stop_callback on_stop(stop, [&] {
      absl::MutexLock lock(mutex);
      stopped = true;
    });
    absl::MutexLock lock(mutex);
    mutex.Await(absl::Condition(&stopped));
  }
  ws->reset();  // closes the connections first
  stop_threads();
  WsServer::ShutdownLibrary();
  LOG(INFO) << "wsc-server stopped";
  return absl::OkStatus();
}

}  // namespace wsc_server

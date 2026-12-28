#ifndef WSC_SERVER_SRC_APP_APP_H_
#define WSC_SERVER_SRC_APP_APP_H_

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <stop_token>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "src/api/api_server.h"
#include "src/api/web_file.h"
#include "src/app/info.h"
#include "src/app/lock_file.h"
#include "src/app/settings.h"
#include "src/config/config_store.h"
#include "src/config/live_tree.h"
#include "src/core/uuid.h"
#include "src/discovery/mdns_announcer.h"
#include "src/metrics/metrics.h"
#include "src/outputs/network_interfaces.h"
#include "src/platform/net_interfaces.h"

namespace wsc_server {

// The server application: builds the components and runs them until asked to
// stop. OS-agnostic; foreground mode and the service wrappers only differ in
// where the stop request comes from.
class App {
 public:
  struct Options {
    std::filesystem::path state_dir;  // persistent state, created if missing
    // The cfg values the command line set (CONFIG.org, layers).
    config::Json cfg_flags = config::Json::object();
    // The network interfaces a generation runs with, read again every
    // `interfaces_check`: a change starts the next generation with the
    // settings that run.
    std::function<absl::StatusOr<std::vector<Ipv4Interface>>()> interfaces =
        ListBroadcastInterfaces;
    absl::Duration interfaces_check = absl::Seconds(5);
    // How long the first start tries the saved settings again before it
    // falls back: at boot an address or a port may come late.
    absl::Duration start_retry = absl::Seconds(30);
    std::span<const WebFile> web_files = {};  // served beside the JSON API
  };

  static absl::StatusOr<std::unique_ptr<App>> Create(const Options& options);

  App(const App&) = delete;
  App& operator=(const App&) = delete;
  ~App();

  // Runs generations until `stop` is requested: each is built from the
  // current settings and runs until a restart is requested (CONFIG.org,
  // "Restart", D-40). Fails when none could start; once one has run, it
  // tries again until one starts.
  absl::Status Run(std::stop_token stop);

  // Asks Run to restart; returns the answer to POST /api/v1/restart.
  // Thread-safe; does not wait.
  config::Json RequestRestart() ABSL_LOCKS_EXCLUDED(mutex_);

  [[nodiscard]] const Uuid& server_id() const { return server_id_; }
  // The settings of the generation that runs, or will run first.
  [[nodiscard]] const Settings& settings() const { return settings_; }
  // 0 before the first generation runs. Thread-safe.
  [[nodiscard]] uint64_t generation() const { return status_.generation(); }
  // What the JSON API serves; thread-safe.
  [[nodiscard]] config::ConfigStore& store() { return *store_; }
  [[nodiscard]] const config::LiveTree& info() const { return info_; }
  [[nodiscard]] config::LiveTree& state() { return state_; }

 private:
  // kRestart: with the saved settings. kAgain: with those asked for before,
  // since they could not start and the network changed or time passed.
  enum class Outcome : uint8_t { kStop, kRestart, kAgain };

  App(const Uuid& server_id, Options options,
      std::unique_ptr<LiveSettings> live,
      std::unique_ptr<config::ConfigStore> store,
      std::unique_ptr<LockFile> locks, config::Json cfg, Settings settings);

  // Builds the components from settings_, runs them until a stop or
  // restart request, and tears them down again. Fails, having torn down
  // what it built, when they cannot start.
  absl::StatusOr<Outcome> RunGeneration();
  // Starts the JSON API, or starts it again when its options changed.
  absl::Status EnsureApi(const ApiServer::Options& options);
  // Announces the running endpoints with `port` the WebSocket port, starting
  // the announcer when the API has none.
  void Announce(uint16_t port) ABSL_LOCKS_EXCLUDED(announce_mutex_);
  // Reads the network interfaces; returns whether those in use changed.
  bool RefreshNetwork();
  // Until a stop or a restart request; meanwhile looks for changes of the
  // network interfaces.
  Outcome WaitForStopOrRestart() ABSL_LOCKS_EXCLUDED(mutex_);

  // The stop or restart request that is there or comes within `time`.
  std::optional<Outcome> RequestWithin(absl::Duration time)
      ABSL_LOCKS_EXCLUDED(mutex_);

  Uuid server_id_;
  Options options_;
  std::unique_ptr<LiveSettings> live_;  // follows store_
  std::unique_ptr<config::ConfigStore> store_;
  std::unique_ptr<LockFile> locks_;
  config::Json cfg_;   // the effective cfg settings_ came from
  Settings settings_;  // what the current generation runs with
  // Counts across restarts; the components of each generation count into it.
  Metrics metrics_;
  NetworkInterfaces network_;
  config::LiveTree state_;
  config::LiveTree info_;
  const SystemClock clock_;
  ServerStatus status_{clock_};
  std::unique_ptr<ApiServer> api_;
  ApiServer::Options api_options_;  // what api_ runs with
  bool fallback_ = false;  // RunGeneration runs the last settings that worked
  // What is announced over mDNS (F-60), for as long as the API runs.
  absl::Mutex announce_mutex_;
  Announcement announcement_ ABSL_GUARDED_BY(announce_mutex_);
  std::unique_ptr<MdnsAnnouncer> announcer_ ABSL_GUARDED_BY(announce_mutex_);

  absl::Mutex mutex_;
  bool stopped_ ABSL_GUARDED_BY(mutex_) = false;
  bool restart_requested_ ABSL_GUARDED_BY(mutex_) = false;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_APP_APP_H_

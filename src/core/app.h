#ifndef WSC_SERVER_SRC_CORE_APP_H_
#define WSC_SERVER_SRC_CORE_APP_H_

#include <filesystem>
#include <memory>
#include <stop_token>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "src/config/config_store.h"
#include "src/core/settings.h"
#include "src/core/uuid.h"
#include "src/usb_dmx/usb_dmx_config.h"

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
    // USB DMX devices and their universes (D-36); none: devices are listed
    // but never written to.
    usb_dmx::UsbDmxConfig usb_dmx;
  };

  static absl::StatusOr<std::unique_ptr<App>> Create(const Options& options);

  App(const App&) = delete;
  App& operator=(const App&) = delete;

  // Blocks until `stop` is requested.
  absl::Status Run(std::stop_token stop);

  [[nodiscard]] const Uuid& server_id() const { return server_id_; }
  [[nodiscard]] const Settings& settings() const { return settings_; }

 private:
  App(const Uuid& server_id, Options options,
      std::unique_ptr<config::ConfigStore> store, Settings settings)
      : server_id_(server_id),
        options_(std::move(options)),
        store_(std::move(store)),
        settings_(std::move(settings)) {}

  Uuid server_id_;
  Options options_;
  std::unique_ptr<config::ConfigStore> store_;
  Settings settings_;  // as the server started
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_CORE_APP_H_

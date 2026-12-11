#ifndef WSC_SERVER_SRC_CORE_APP_H_
#define WSC_SERVER_SRC_CORE_APP_H_

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <stop_token>
#include <string>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "src/core/uuid.h"
#include "src/shaping/universe_merge.h"
#include "src/shaping/universe_stream.h"
#include "src/translators/sacn/sacn_to_wsc.h"
#include "src/usb_dmx/usb_dmx_config.h"

namespace wsc_server {

// The server application: builds the components and runs them until asked to
// stop. OS-agnostic; foreground mode and the service wrappers only differ in
// where the stop request comes from.
class App {
 public:
  struct Options {
    std::filesystem::path state_dir;  // persistent state, created if missing
    uint16_t port = 4515;             // ws://host:port/ws; 0 = any free port
    std::string bind_address;         // empty = all interfaces
    // The sACN output's merge of several sources and its loss action
    // (D-22, D-23).
    Arbitration sacn_arbitration = Arbitration::kPriorityHtp;
    LossAction sacn_loss_action = LossAction::kHold;
    // The same for the Art-Net output, whether it sends ArtSync, and
    // whether it follows Art-Net 4 to the letter (D-38).
    Arbitration artnet_arbitration = Arbitration::kPriorityHtp;
    LossAction artnet_loss_action = LossAction::kHold;
    bool artnet_sync = false;
    bool artnet_strict = false;
    // E1.31 input (F-30..F-33); none: no sACN input socket.
    std::vector<SacnInputRoute> sacn_input;
    std::array<uint8_t, 4> sacn_input_interface{};  // 0.0.0.0: OS default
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

 private:
  App(const Uuid& server_id, Options options)
      : server_id_(server_id), options_(std::move(options)) {}

  Uuid server_id_;
  Options options_;
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_CORE_APP_H_

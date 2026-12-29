#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/flags/reflection.h"
#include "absl/flags/usage.h"
#include "absl/flags/usage_config.h"
#include "absl/log/globals.h"
#include "absl/log/initialize.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc/status_macros.h"
#include "src/app/app.h"
#include "src/config/json_pointer.h"
#include "src/core/version.h"
#include "src/platform/paths.h"
#include "src/service/log_file.h"
#include "src/service/service.h"
#include "src/usb_dmx/usb_dmx_config.h"
#include "src/usb_dmx/widget.h"
#include "src/web_app/web_app.h"

ABSL_FLAG(std::string, state_dir, "",
          "Directory for persistent state (server ID, configuration). "
          "Default: the per-user configuration directory.");

ABSL_FLAG(std::string, log_file, "",
          "File that gets the log too, for a service whose stderr nobody "
          "keeps. At 10 MB it becomes <file>.1 and a new one starts.");

ABSL_FLAG(uint16_t, port, 4515,
          "Port of the WebSocket endpoint ws://host:port/ws.");
ABSL_FLAG(uint16_t, api_port, 4516, "Port of the JSON API /api/v1.");
ABSL_FLAG(std::string, bind_address, "",
          "Address to listen on. Default: all interfaces.");
ABSL_FLAG(std::string, sacn_merge, "htp",
          "How the sACN output merges sources of equal priority on one "
          "universe: htp (highest value per channel) or ltp (latest write).");
ABSL_FLAG(std::string, sacn_loss_action, "hold",
          "What an sACN output universe does when its last source is lost: "
          "hold (keep sending the last levels) or release (stop, with "
          "stream termination).");
ABSL_FLAG(std::string, artnet_merge, "htp",
          "How the Art-Net output merges sources of equal priority on one "
          "universe: htp (highest value per channel) or ltp (latest write).");
ABSL_FLAG(std::string, artnet_loss_action, "hold",
          "What an Art-Net output universe does when its last source is "
          "lost: hold (keep sending the last levels) or release (stop).");
ABSL_FLAG(bool, artnet_sync, false,
          "Broadcast an ArtSync after each round of ArtDmx, so that nodes "
          "output all universes together.");
ABSL_FLAG(bool, artnet_enabled, true,
          "Send Art-Net. Off, the next hop (--wsc_next) gets it instead.");
ABSL_FLAG(std::string, wsc_next, "",
          "The next hop, ws://<host>:<port>: another server that gets the "
          "packets this one cannot output, a protocol it does not send, a "
          "device it does not have, or a target outside its networks.");
ABSL_FLAG(bool, artnet_strict, false,
          "Follow Art-Net 4 to the letter: send multicast universes only "
          "by unicast to the nodes that subscribe to them, skip targeted "
          "ArtPolls, and delay ArtPollReplies randomly. Otherwise broadcast "
          "them, which older nodes need.");
ABSL_FLAG(std::vector<std::string>, wsc_peers, {},
          "The JSON APIs, <host>:<port>, of other servers to use as peers, "
          "besides those that mDNS finds.");
ABSL_FLAG(bool, wsc_find_peers, true,
          "Find the other servers on the network by mDNS, and pass them what "
          "they are better placed to output.");
ABSL_FLAG(std::vector<std::string>, sacn_input, {},
          "E1.31 input routes, comma-separated: <in>:<output>/<out> sends "
          "input universe <in> on as universe <out> of an output: sacn (the "
          "default: <in>:<out>), artnet or dmx512 (USB DMX ports). sacn is "
          "sent multicast and artnet to every node, or both unicast with "
          "@a.b.c.d[:port] at the end.");
ABSL_FLAG(std::vector<std::string>, usb_dmx, {},
          "USB DMX device and its universes, "
          "<serial|@location|key>=<kind|auto>:<universe>[+<universe>...], "
          "e.g. EN123456=auto:3+4; see tools/usb_dmx_list");
// The input follows /server/interfaces, as the outputs do.
ABSL_RETIRED_FLAG(std::string, sacn_input_interface, "", "");

namespace wsc_server {
namespace {

// The cfg values the command line changed from the flags' defaults: only
// those, so that stored values and node defaults apply to the rest
// (CONFIG.org, layers).
config::Json CfgFlags() {
  config::Json flags = config::Json::object();
  const auto set = [&flags](std::string_view flag, std::string_view path,
                            config::Json value) {
    // A flag set to its default changes nothing, so it can be left out.
    const absl::CommandLineFlag* reflected = absl::FindCommandLineFlag(flag);
    if (reflected->CurrentValue() != reflected->DefaultValue()) {
      config::Make(flags, *config::ParsePointer(path)) = std::move(value);
    }
  };
  set("port", "/server/port", absl::GetFlag(FLAGS_port));
  set("api_port", "/server/api_port", absl::GetFlag(FLAGS_api_port));
  set("bind_address", "/server/bind_address",
      absl::GetFlag(FLAGS_bind_address));
  set("sacn_merge", "/outputs/sacn/merge", absl::GetFlag(FLAGS_sacn_merge));
  set("sacn_loss_action", "/outputs/sacn/loss_action",
      absl::GetFlag(FLAGS_sacn_loss_action));
  set("artnet_merge", "/outputs/artnet/merge",
      absl::GetFlag(FLAGS_artnet_merge));
  set("artnet_loss_action", "/outputs/artnet/loss_action",
      absl::GetFlag(FLAGS_artnet_loss_action));
  set("artnet_enabled", "/outputs/artnet/enabled",
      absl::GetFlag(FLAGS_artnet_enabled));
  set("wsc_next", "/outputs/wsc/next", absl::GetFlag(FLAGS_wsc_next));
  set("wsc_peers", "/outputs/wsc/peers", absl::GetFlag(FLAGS_wsc_peers));
  set("wsc_find_peers", "/outputs/wsc/find_peers",
      absl::GetFlag(FLAGS_wsc_find_peers));
  set("artnet_sync", "/outputs/artnet/sync", absl::GetFlag(FLAGS_artnet_sync));
  set("artnet_strict", "/outputs/artnet/strict",
      absl::GetFlag(FLAGS_artnet_strict));
  set("sacn_input", "/inputs/sacn/routes", absl::GetFlag(FLAGS_sacn_input));
  return flags;
}

// --usb_dmx as the cfg value /usb_dmx/devices.
absl::StatusOr<config::Json> UsbDmxDevices() {
  config::Json devices = config::Json::object();
  for (const std::string& text : absl::GetFlag(FLAGS_usb_dmx)) {
    absl::StatusOr<usb_dmx::DeviceAssignment> assignment =
        usb_dmx::ParseDeviceAssignment(text);
    if (!assignment.ok()) return assignment.status();
    const std::optional<usb_dmx::WidgetKind> kind = assignment->kind;
    std::string_view kind_name = "auto";
    if (kind.has_value()) kind_name = usb_dmx::TraitsOf(*kind).api_name;
    devices[assignment->device] = {{"kind", kind_name},
                                   {"universes", assignment->universes}};
  }
  return devices;
}

absl::Status Main() {
  std::filesystem::path state_dir = absl::GetFlag(FLAGS_state_dir);
  if (state_dir.empty()) {
    auto default_dir = DefaultStateDir(ProcessEnv);
    if (!default_dir.ok()) return default_dir.status();
    state_dir = *std::move(default_dir);
  }

  absl::StatusOr<config::Json> usb_dmx = UsbDmxDevices();
  if (!usb_dmx.ok()) return usb_dmx.status();
  config::Json cfg_flags = CfgFlags();
  if (!usb_dmx->empty()) cfg_flags["usb_dmx"]["devices"] = *std::move(usb_dmx);

  const auto app = App::Create({.state_dir = state_dir,
                                .cfg_flags = std::move(cfg_flags),
                                .web_files = WebAppFiles()});
  if (!app.ok()) return app.status();
  return RunService([&app](std::stop_token stop) { return (*app)->Run(stop); });
}

}  // namespace
}  // namespace wsc_server

int main(int argc, char** argv) {
  absl::SetProgramUsageMessage("Web Show Control (WSC) gateway server.");
  absl::FlagsUsageConfig usage;
  usage.version_string = [] {
    return absl::StrCat(wsc_server::Version(), "\n");
  };
  absl::SetFlagsUsageConfig(usage);
  absl::ParseCommandLine(argc, argv);
  absl::InitializeLog();
  absl::SetStderrThreshold(absl::LogSeverityAtLeast::kInfo);
  std::optional<wsc_server::LogFile> log_file;
  if (const std::string file = absl::GetFlag(FLAGS_log_file); !file.empty()) {
    log_file.emplace(file);
  }

  wsc_server::IgnoreBrokenPipes();
  const absl::Status status = wsc_server::Main();
  if (status.ok()) return EXIT_SUCCESS;

  LOG(ERROR) << status;
  return EXIT_FAILURE;
}

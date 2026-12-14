#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <span>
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
#include "src/config/json_pointer.h"
#include "src/core/app.h"
#include "src/core/version.h"
#include "src/platform/paths.h"
#include "src/platform/service.h"
#include "src/usb_dmx/usb_dmx_config.h"
#include "src/usb_dmx/widget.h"

ABSL_FLAG(std::string, state_dir, "",
          "Directory for persistent state (server ID, configuration). "
          "Default: the per-user configuration directory.");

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
ABSL_FLAG(bool, artnet_strict, false,
          "Follow Art-Net 4 to the letter: send multicast universes only "
          "by unicast to the nodes that subscribe to them, skip targeted "
          "ArtPolls, and delay ArtPollReplies randomly. Otherwise broadcast "
          "them, as QLC+ does.");
ABSL_FLAG(std::vector<std::string>, sacn_input, {},
          "E1.31 input routes, comma-separated: <in>:<out> sends input "
          "universe <in> on as sACN universe <out> (multicast); "
          "<in>:<out>@a.b.c.d[:port] sends it unicast.");
ABSL_FLAG(std::vector<std::string>, usb_dmx, {},
          "USB DMX device and its universes, "
          "<serial|@location|key>=<kind|auto>:<universe>[+<universe>...], "
          "e.g. EN123456=auto:3+4; see tools/usb_dmx_list");
ABSL_FLAG(std::string, sacn_input_interface, "",
          "IPv4 address of the interface that joins the sACN input's "
          "multicast groups. Default: chosen by the OS.");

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
  set("artnet_sync", "/outputs/artnet/sync", absl::GetFlag(FLAGS_artnet_sync));
  set("artnet_strict", "/outputs/artnet/strict",
      absl::GetFlag(FLAGS_artnet_strict));
  set("sacn_input", "/inputs/sacn/routes", absl::GetFlag(FLAGS_sacn_input));
  set("sacn_input_interface", "/inputs/sacn/interface",
      absl::GetFlag(FLAGS_sacn_input_interface));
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

// --install-service / --uninstall-service (F-82): absl flags cannot have
// a '-' in their name, so these are taken out of argv before it is parsed.
enum class Action : uint8_t { kRun, kInstall, kUninstall };

Action TakeAction(std::vector<char*>& args) {
  Action action = Action::kRun;
  std::erase_if(args, [&action](const char* arg) {
    const std::string_view word = arg;
    if (word == "--install-service") action = Action::kInstall;
    if (word == "--uninstall-service") action = Action::kUninstall;
    return word == "--install-service" || word == "--uninstall-service";
  });
  return action;
}

// The service runs this executable with the flags given at install, and
// its own state directory unless they name one.
absl::Status Install(std::span<char* const> flags) {
  absl::StatusOr<std::filesystem::path> executable = CurrentExecutable();
  if (!executable.ok()) return executable.status();
  ServiceSpec spec{.executable = *std::move(executable),
                   .args = {flags.begin(), flags.end()}};
  if (absl::GetFlag(FLAGS_state_dir).empty()) {
    absl::StatusOr<std::filesystem::path> dir = ServiceStateDir();
    if (!dir.ok()) return dir.status();
    spec.args.insert(spec.args.begin(),
                     absl::StrCat("--state_dir=", dir->string()));
  }
  RETURN_IF_ERROR(InstallService(spec));
  LOG(INFO) << "installed and started the " << kServiceName << " service";
  return absl::OkStatus();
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

  const auto app =
      App::Create({.state_dir = state_dir, .cfg_flags = std::move(cfg_flags)});
  if (!app.ok()) return app.status();
  return RunService([&app](std::stop_token stop) { return (*app)->Run(stop); });
}

}  // namespace
}  // namespace wsc_server

int main(int argc, char** argv) {
  absl::SetProgramUsageMessage(
      "Web Show Control (WSC) gateway server.\n"
      "  --install-service    install and start it as an OS service with the "
      "other flags given (needs root or an administrator)\n"
      "  --uninstall-service  stop and remove that service");
  absl::FlagsUsageConfig usage;
  usage.version_string = [] {
    return absl::StrCat(wsc_server::Version(), "\n");
  };
  absl::SetFlagsUsageConfig(usage);
  std::vector<char*> args(argv, argv + argc);
  const wsc_server::Action action = wsc_server::TakeAction(args);
  absl::ParseCommandLine(static_cast<int>(args.size()), args.data());
  absl::InitializeLog();
  absl::SetStderrThreshold(absl::LogSeverityAtLeast::kInfo);

  absl::Status status;
  switch (action) {
    case wsc_server::Action::kRun:
      status = wsc_server::Main();
      break;
    case wsc_server::Action::kInstall:
      status = wsc_server::Install(std::span(args).subspan(1));
      break;
    case wsc_server::Action::kUninstall:
      status = wsc_server::UninstallService();
      break;
  }
  if (status.ok()) return EXIT_SUCCESS;

  LOG(ERROR) << status;
  return EXIT_FAILURE;
}

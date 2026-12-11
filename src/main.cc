#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/flags/usage.h"
#include "absl/log/globals.h"
#include "absl/log/initialize.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc/transport.h"
#include "src/core/app.h"
#include "src/platform/foreground.h"
#include "src/platform/paths.h"
#include "src/shaping/universe_merge.h"
#include "src/shaping/universe_stream.h"
#include "src/translators/sacn/sacn_to_wsc.h"
#include "src/usb_dmx/usb_dmx_config.h"

ABSL_FLAG(std::string, state_dir, "",
          "Directory for persistent state (server ID, configuration). "
          "Default: the per-user configuration directory.");

ABSL_FLAG(uint16_t, port, 4515,
          "Port of the WebSocket endpoint ws://host:port/ws.");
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

absl::StatusOr<std::vector<SacnInputRoute>> SacnInputRoutes() {
  std::vector<SacnInputRoute> routes;
  for (const std::string& text : absl::GetFlag(FLAGS_sacn_input)) {
    absl::StatusOr<SacnInputRoute> route = ParseSacnInputRoute(text);
    if (!route.ok()) return route.status();
    routes.push_back(*std::move(route));
  }
  return routes;
}

absl::StatusOr<std::array<uint8_t, 4>> SacnInputInterface() {
  const std::string text = absl::GetFlag(FLAGS_sacn_input_interface);
  if (text.empty()) return std::array<uint8_t, 4>{};
  const absl::StatusOr<wsc::Ipv4AddrData> addr =
      wsc::ParseIpv4AddrData(text, 0);
  if (!addr.ok() || text.find(':') != std::string::npos) {
    return absl::InvalidArgumentError(
        absl::StrCat("--sacn_input_interface \"", text, "\" is not a.b.c.d"));
  }
  return std::array<uint8_t, 4>{(*addr)[0], (*addr)[1], (*addr)[2], (*addr)[3]};
}

absl::StatusOr<Arbitration> ParseMerge(std::string_view flag,
                                       std::string_view text) {
  if (text == "htp") return Arbitration::kPriorityHtp;
  if (text == "ltp") return Arbitration::kPriorityLtp;
  return absl::InvalidArgumentError(
      absl::StrCat("--", flag, " \"", text, "\" is not htp or ltp"));
}

absl::StatusOr<LossAction> ParseLossAction(std::string_view flag,
                                           std::string_view text) {
  if (text == "hold") return LossAction::kHold;
  if (text == "release") return LossAction::kRelease;
  return absl::InvalidArgumentError(
      absl::StrCat("--", flag, " \"", text, "\" is not hold or release"));
}

absl::StatusOr<usb_dmx::UsbDmxConfig> UsbDmxConfig() {
  usb_dmx::UsbDmxConfig config;
  for (const std::string& text : absl::GetFlag(FLAGS_usb_dmx)) {
    absl::StatusOr<usb_dmx::DeviceAssignment> assignment =
        usb_dmx::ParseDeviceAssignment(text);
    if (!assignment.ok()) return assignment.status();
    config.devices.push_back(*std::move(assignment));
  }
  return config;
}

absl::Status Main() {
  std::filesystem::path state_dir = absl::GetFlag(FLAGS_state_dir);
  if (state_dir.empty()) {
    auto default_dir = DefaultStateDir(ProcessEnv);
    if (!default_dir.ok()) return default_dir.status();
    state_dir = *std::move(default_dir);
  }

  absl::StatusOr<std::vector<SacnInputRoute>> sacn_input = SacnInputRoutes();
  if (!sacn_input.ok()) return sacn_input.status();
  const absl::StatusOr<std::array<uint8_t, 4>> sacn_interface =
      SacnInputInterface();
  if (!sacn_interface.ok()) return sacn_interface.status();
  const absl::StatusOr<Arbitration> merge =
      ParseMerge("sacn_merge", absl::GetFlag(FLAGS_sacn_merge));
  if (!merge.ok()) return merge.status();
  const absl::StatusOr<LossAction> loss = ParseLossAction(
      "sacn_loss_action", absl::GetFlag(FLAGS_sacn_loss_action));
  if (!loss.ok()) return loss.status();
  const absl::StatusOr<Arbitration> artnet_merge =
      ParseMerge("artnet_merge", absl::GetFlag(FLAGS_artnet_merge));
  if (!artnet_merge.ok()) return artnet_merge.status();
  const absl::StatusOr<LossAction> artnet_loss = ParseLossAction(
      "artnet_loss_action", absl::GetFlag(FLAGS_artnet_loss_action));
  if (!artnet_loss.ok()) return artnet_loss.status();
  absl::StatusOr<usb_dmx::UsbDmxConfig> usb_dmx = UsbDmxConfig();
  if (!usb_dmx.ok()) return usb_dmx.status();

  const auto app =
      App::Create({.state_dir = state_dir,
                   .port = absl::GetFlag(FLAGS_port),
                   .bind_address = absl::GetFlag(FLAGS_bind_address),
                   .sacn_arbitration = *merge,
                   .sacn_loss_action = *loss,
                   .artnet_arbitration = *artnet_merge,
                   .artnet_loss_action = *artnet_loss,
                   .artnet_sync = absl::GetFlag(FLAGS_artnet_sync),
                   .artnet_strict = absl::GetFlag(FLAGS_artnet_strict),
                   .sacn_input = *std::move(sacn_input),
                   .sacn_input_interface = *sacn_interface,
                   .usb_dmx = *std::move(usb_dmx)});
  if (!app.ok()) return app.status();
  return RunInForeground(
      [&app](std::stop_token stop) { return (*app)->Run(stop); });
}

}  // namespace
}  // namespace wsc_server

int main(int argc, char** argv) {
  absl::SetProgramUsageMessage("Web Show Control (WSC) gateway server.");
  absl::ParseCommandLine(argc, argv);
  absl::InitializeLog();
  absl::SetStderrThreshold(absl::LogSeverityAtLeast::kInfo);

  const absl::Status status = wsc_server::Main();
  if (status.ok()) return EXIT_SUCCESS;

  LOG(ERROR) << status;
  return EXIT_FAILURE;
}

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <stop_token>
#include <string>
#include <utility>

#include "absl/flags/flag.h"
#include "absl/flags/parse.h"
#include "absl/flags/usage.h"
#include "absl/log/globals.h"
#include "absl/log/initialize.h"
#include "absl/log/log.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "src/core/app.h"
#include "src/platform/foreground.h"
#include "src/platform/paths.h"
#include "src/shaping/universe_merge.h"
#include "src/shaping/universe_stream.h"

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

namespace wsc_server {
namespace {

absl::StatusOr<Arbitration> SacnMerge() {
  const std::string text = absl::GetFlag(FLAGS_sacn_merge);
  if (text == "htp") return Arbitration::kPriorityHtp;
  if (text == "ltp") return Arbitration::kPriorityLtp;
  return absl::InvalidArgumentError(
      absl::StrCat("--sacn_merge \"", text, "\" is not htp or ltp"));
}

absl::StatusOr<LossAction> SacnLossAction() {
  const std::string text = absl::GetFlag(FLAGS_sacn_loss_action);
  if (text == "hold") return LossAction::kHold;
  if (text == "release") return LossAction::kRelease;
  return absl::InvalidArgumentError(
      absl::StrCat("--sacn_loss_action \"", text, "\" is not hold or release"));
}

absl::Status Main() {
  std::filesystem::path state_dir = absl::GetFlag(FLAGS_state_dir);
  if (state_dir.empty()) {
    auto default_dir = DefaultStateDir(ProcessEnv);
    if (!default_dir.ok()) return default_dir.status();
    state_dir = *std::move(default_dir);
  }

  const absl::StatusOr<Arbitration> merge = SacnMerge();
  if (!merge.ok()) return merge.status();
  const absl::StatusOr<LossAction> loss = SacnLossAction();
  if (!loss.ok()) return loss.status();

  const auto app =
      App::Create({.state_dir = state_dir,
                   .port = absl::GetFlag(FLAGS_port),
                   .bind_address = absl::GetFlag(FLAGS_bind_address),
                   .sacn_arbitration = *merge,
                   .sacn_loss_action = *loss});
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

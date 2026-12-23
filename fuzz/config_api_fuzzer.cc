// libFuzzer target for what the JSON API does with a request: the input is a
// path, then optionally '\n' and a PATCH body. The path is read in every cfg
// layer, as schema, and in a live tree; the body is parsed, patched into the
// real cfg nodes, and read back as settings. Every answer and error is dumped
// as the API sends it. The body is also read as a config file from disk, as
// a server start reads it. Property: no crash. JSON_NOEXCEPTION turns any
// misuse of the JSON library into an abort, so this finds the class of /%FF and
// of deeply nested bodies.

#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "src/app/settings.h"
#include "src/common/config_error.h"
#include "src/common/json_text.h"
#include "src/config/config_store.h"
#include "src/config/live_tree.h"

namespace {

using wsc_server::config::ConfigStore;
using wsc_server::config::DumpJson;
using wsc_server::config::ErrorDocument;
using wsc_server::config::Json;
using wsc_server::config::LiveTree;

// One file per process: libFuzzer's -jobs runs several at once.
const std::filesystem::path& ConfigFile() {
  static const std::filesystem::path file =
      std::filesystem::temp_directory_path() /
      absl::StrCat("wsc_config_api_fuzzer_", ::getpid(), ".json");
  return file;
}

void Answer(const absl::StatusOr<Json>& result) {
  (void)DumpJson(result.ok() ? *result : ErrorDocument(result.status()));
}

// What a server start does with `file` as config.json: a file it cannot use
// fails Open; any other must register and read back as settings.
void StartFrom(const Json& file) {
  const std::filesystem::path path =
      ConfigFile().string() + std::string(".start");
  if (!(std::ofstream(path) << file.dump())) return;
  wsc_server::LiveSettings settings;  // outlives the store
  absl::StatusOr<std::unique_ptr<ConfigStore>> store = ConfigStore::Open(path);
  if (!store.ok()) return;
  if (!wsc_server::RegisterSettings(**store, Json::object(), settings).ok()) {
    std::abort();  // a stored value that does not fit is dropped, never fatal
  }
  const absl::StatusOr<Json> cfg = (*store)->Get("");
  if (!cfg.ok() || !wsc_server::ReadSettings(*cfg).ok()) std::abort();
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  const std::string_view text(reinterpret_cast<const char*>(data), size);
  const size_t newline = text.find('\n');
  const std::string_view path = text.substr(0, newline);

  std::error_code ec;
  std::filesystem::remove(ConfigFile(), ec);
  wsc_server::LiveSettings settings;  // outlives the store
  absl::StatusOr<std::unique_ptr<ConfigStore>> store =
      ConfigStore::Open(ConfigFile());
  if (!store.ok() ||
      !wsc_server::RegisterSettings(**store, Json::object(), settings).ok()) {
    std::abort();  // the real nodes always register on an empty store
  }
  LiveTree live;
  (void)live.Register({.path = "/server",
                       .schema = {{"type", "object"}},
                       .get = [] { return Json({{"name", "fuzz"}}); }});

  for (const ConfigStore::Layer layer :
       {ConfigStore::Layer::kEffective, ConfigStore::Layer::kStored,
        ConfigStore::Layer::kFlags, ConfigStore::Layer::kDefaults}) {
    Answer((*store)->Get(path, layer));
  }
  Answer((*store)->Schema(path));
  Answer(live.Get(path));
  Answer(live.Schema(path));

  if (newline != std::string_view::npos) {
    const absl::StatusOr<Json> patch =
        wsc_server::config::ParseJson(text.substr(newline + 1));
    if (!patch.ok()) {
      Answer(patch.status());
      return 0;
    }
    if (patch->is_object()) StartFrom(*patch);
    const absl::StatusOr<uint64_t> revision =
        (*store)->Patch(path, *patch, std::nullopt);
    if (!revision.ok()) {
      Answer(revision.status());
      return 0;
    }
    const absl::StatusOr<Json> cfg = (*store)->Get("");
    Answer(cfg);
    if (cfg.ok()) (void)wsc_server::ReadSettings(*cfg);  // what a restart reads
  }
  return 0;
}

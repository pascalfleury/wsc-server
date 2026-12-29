#include "src/app/app.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <stop_token>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <tuple>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/notification.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/packet.h"
#include "libwsc/testing/packets.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"
#include "libwsc_server/asio.h"
#include "libwsc_server/clock.h"
#include "libwsc_server/ws_client.h"
#include "libwsc_server/ws_server.h"
#include "src/api/schema_texts.h"
#include "src/app/settings.h"
#include "src/app/universe_settings.h"
#include "src/common/config_error.h"
#include "src/config/config_store.h"
#include "src/config/param.h"
#include "src/config/schema_check.h"
#include "src/memory/frame_pool.h"
#include "src/platform/net_interfaces.h"
#include "src/usb_dmx/usb_dmx_config.h"
#include "src/usb_dmx/widget.h"

namespace wsc_server {
namespace {

class AppTest : public testing::Test {
 protected:
  void SetUp() override {
    const auto* info = testing::UnitTest::GetInstance()->current_test_info();
    options_.state_dir = std::filesystem::path(testing::TempDir()) /
                         (std::string("wsc_app_") + info->name());
    std::filesystem::remove_all(options_.state_dir, ignored_);
    // Never clash with a running server.
    options_.cfg_flags = {
        {"server",
         {{"port", 0}, {"api_port", 0}, {"bind_address", "127.0.0.1"}}}};
  }
  void TearDown() override {
    std::filesystem::remove_all(options_.state_dir, ignored_);
  }

  App::Options options_;
  std::error_code ignored_;
};

TEST_F(AppTest, KeepsItsServerIdAcrossRestarts) {
  const auto first = App::Create(options_);
  ASSERT_TRUE(first.ok()) << first.status();
  const auto second = App::Create(options_);
  ASSERT_TRUE(second.ok()) << second.status();
  EXPECT_EQ((*second)->server_id(), (*first)->server_id());
}

TEST_F(AppTest, CreateFailsWhenStateDirCannotBeUsed) {
  { std::ofstream touch(options_.state_dir); }  // a file, not a directory
  EXPECT_FALSE(App::Create(options_).ok());
}

TEST_F(AppTest, RejectedFlagsNameTheValueAndTheReason) {
  options_.cfg_flags["outputs"] = {{"artnet", {{"merge", "xtp"}}}};
  const auto app = App::Create(options_);
  ASSERT_FALSE(app.ok());
  EXPECT_EQ(app.status().message(),
            "rejected command line: /outputs/artnet/merge: \"xtp\" is not one "
            "of htp, ltp");
}

TEST_F(AppTest, StoredConfigOverridesTheFlags) {
  std::filesystem::create_directories(options_.state_dir);
  std::ofstream(options_.state_dir / "config.json")
      << R"({"inputs": {"sacn": {"routes": ["1:2"]}}})";
  options_.cfg_flags["inputs"] = {{"sacn", {{"routes", {"5:6"}}}}};
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  ASSERT_EQ((*app)->settings().sacn_input.size(), 1u);
  EXPECT_EQ((*app)->settings().sacn_input[0].input_universe, 1);
}

TEST_F(AppTest, UsbDmxDevicesComeFromTheFlagsAndTheStore) {
  std::filesystem::create_directories(options_.state_dir);
  std::ofstream(options_.state_dir / "config.json") << R"({"usb_dmx":
      {"devices": {"@1-1.2": {"kind": "open-dmx", "universes": [5]}}}})";
  options_.cfg_flags["usb_dmx"] = {
      {"devices", {{"EN1", {{"kind", "auto"}, {"universes", {3, 4}}}}}}};
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  EXPECT_THAT(
      (*app)->settings().usb_dmx.devices,
      testing::ElementsAre(
          usb_dmx::DeviceAssignment{.device = "@1-1.2",
                                    .kind = usb_dmx::WidgetKind::kOpenDmx,
                                    .universes = {5}},
          usb_dmx::DeviceAssignment{
              .device = "EN1", .kind = std::nullopt, .universes = {3, 4}}));
}

TEST_F(AppTest, UsbDmxDevicesAreCheckedAndApplyAtTheNextRestart) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  config::ConfigStore& store = (*app)->store();
  EXPECT_EQ(store.Schema("/usb_dmx/devices/EN1/universes").value()["type"],
            "array");

  const absl::Status bad_kind =
      store.Patch("/usb_dmx/devices", {{"EN1", {{"kind", "dmx-9000"}}}})
          .status();
  EXPECT_EQ(config::ErrorDocument(bad_kind)["error"]["details"][0]["path"],
            "/usb_dmx/devices/EN1/kind");
  const absl::Status no_device =
      store.Patch("/usb_dmx/devices", {{"@", {{"universes", {1}}}}}).status();
  EXPECT_EQ(config::ErrorDocument(no_device)["error"]["details"][0]["code"],
            "bad_device");

  ASSERT_TRUE(store.Patch("/usb_dmx/devices/EN1", {{"universes", {7}}}).ok());
  const config::Json pending = store.PendingRestart();
  ASSERT_EQ(pending.size(), 1u);
  EXPECT_EQ(pending[0]["path"], "/usb_dmx/devices");
}

// The details' codes of a rejected patch.
std::vector<std::string> Codes(const absl::Status& status) {
  std::vector<std::string> codes;
  if (status.ok()) return codes;
  const config::Json error = config::ErrorDocument(status);
  for (const config::Json& detail : error["error"]["details"]) {
    codes.push_back(detail["code"].get<std::string>());
  }
  return codes;
}

TEST_F(AppTest, RangeTablesAreCheckedWhenSaved) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  config::ConfigStore& store = (*app)->store();
  const auto patch = [&store](std::string_view path,
                              const config::Json& value) {
    return store.Patch(path, value).status();
  };
  const config::Json fog = {
      {"first", 10}, {"last", 11}, {"merge", "exclusive"}};

  // F-29: an exclusive range has no default loss action.
  EXPECT_THAT(Codes(patch("/outputs/sacn/ranges", {{"1", {fog}}})),
              testing::ElementsAre("no_loss_action"));
  config::Json safe = fog;
  safe["on_loss"] = "safe_value";
  EXPECT_THAT(Codes(patch("/outputs/sacn/ranges", {{"1", {safe}}})),
              testing::ElementsAre("bad_safe_value"));
  safe["safe_value"] = {0, 0};
  const config::Json lights = {{"first", 1}, {"last", 10}, {"merge", "htp"}};
  EXPECT_THAT(Codes(patch("/outputs/sacn/ranges", {{"1", {safe, lights}}})),
              testing::ElementsAre("bad_range"));
  EXPECT_THAT(Codes(patch("/outputs/sacn/ranges", {{"64000", {safe}}})),
              testing::ElementsAre("bad_universe"));
  EXPECT_THAT(Codes(patch("/outputs/sacn/ranges", {{"0", {safe}}})),
              testing::ElementsAre("bad_universe"));
  EXPECT_THAT(Codes(patch("/outputs/dmx512/ranges", {{"-1", {safe}}})),
              testing::ElementsAre("bad_universe"));
  EXPECT_THAT(Codes(patch("/outputs/artnet", {{"loss_action", "release"},
                                              {"ranges", {{"0", {safe}}}}})),
              testing::ElementsAre("release_with_exclusive"));

  ASSERT_TRUE(patch("/outputs/sacn/ranges", {{"1", {safe}}}).ok());
  ASSERT_TRUE(patch("/outputs/dmx512/ranges", {{"7", {safe}}}).ok());
}

TEST_F(AppTest, OscMapIsCheckedWhenSaved) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  config::ConfigStore& store = (*app)->store();
  const auto codes = [&store](const config::Json& changes) {
    config::Json entry = {{"address", "env.zone.INDEX.density"},
                          {"message", "param"},
                          {"path", "/fog/{index}"},
                          {"type", "float32"},
                          {"on_loss", "safe_value"},
                          {"safe_value", 0}};
    entry.merge_patch(changes);
    return Codes(
        store.Patch("/outputs/osc/map", config::Json::array({entry})).status());
  };
  using testing::ElementsAre;
  EXPECT_THAT(codes({{"address", "zone.INDEX"}}), ElementsAre("bad_address"));
  EXPECT_THAT(codes({{"destination", "fog-machine"}}),
              ElementsAre("bad_destination"));
  EXPECT_THAT(codes({{"path", "/{index}/{index}"}}), ElementsAre("bad_path"));
  EXPECT_THAT(codes({{"action", "start"}}), ElementsAre("wrong_message"));
  EXPECT_THAT(codes({{"on_loss", nullptr}, {"safe_value", nullptr}}),
              ElementsAre("no_loss_action"));  // F-29
  EXPECT_THAT(codes({{"safe_value", nullptr}}), ElementsAre("bad_safe_value"));
  EXPECT_THAT(codes({{"safe_value", "off"}}), ElementsAre("bad_safe_value"));
  EXPECT_THAT(codes({{"type", nullptr}}), ElementsAre("bad_safe_value"));
  EXPECT_THAT(codes({{"type", "int8"}}), ElementsAre("enum"));
  EXPECT_THAT(codes(config::Json::object()), testing::IsEmpty());
  const config::Json pending = store.PendingRestart();
  ASSERT_EQ(pending.size(), 1u);
  EXPECT_EQ(pending[0]["path"], "/outputs/osc/map");
}

TEST_F(AppTest, RdmIsOffUntilConfigured) {
  options_.cfg_flags["outputs"] = {{"rdm", {{"exclude", {3, 32767}}}}};
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  EXPECT_FALSE((*app)->settings().rdm_enabled);
  EXPECT_THAT((*app)->settings().rdm_excluded, testing::ElementsAre(3, 32767));
  config::ConfigStore& store = (*app)->store();
  EXPECT_THAT(Codes(store.Patch("/outputs/rdm/exclude", {32768}).status()),
              testing::ElementsAre("maximum"));
  EXPECT_THAT(Codes(store.Patch("/outputs/rdm/rdmnet_broker", "desk").status()),
              testing::ElementsAre("bad_address"));
  EXPECT_THAT(Codes(store.Patch("/outputs/rdm/rdmnet_scope", "").status()),
              testing::ElementsAre("minLength"));
  ASSERT_TRUE(store.Patch("/outputs/rdm/enabled", true).ok());
  EXPECT_EQ(store.PendingRestart().size(), 1u);
}

TEST_F(AppTest, PeersAreNamesOrAddressesWithAPort) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  config::ConfigStore& store = (*app)->store();
  const auto peers = [&store](const config::Json& value) {
    return Codes(store.Patch("/outputs/wsc/peers", value).status());
  };
  EXPECT_THAT(peers({"desk.local:4516", "10.0.0.2:4516", "[fe80::1]:4516"}),
              testing::IsEmpty());
  EXPECT_THAT(peers({"fe80::1:4516"}), testing::ElementsAre("pattern"));
  EXPECT_THAT(peers({"desk.local"}), testing::ElementsAre("pattern"));
}

TEST_F(AppTest, ListsInTheSettingsAreCapped) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  config::Json peers = config::Json::array();
  for (int i = 0; i < 64; ++i) {
    peers.push_back(absl::StrCat("10.0.0.", i, ":4516"));
  }
  config::ConfigStore& store = (*app)->store();
  EXPECT_TRUE(store.Patch("/outputs/wsc/peers", peers).ok());
  peers.push_back("10.0.1.1:4516");
  EXPECT_THAT(Codes(store.Patch("/outputs/wsc/peers", peers).status()),
              testing::ElementsAre("maxItems"));
}

// Saved values, flags and changes all reach the settings that apply live.
TEST_F(AppTest, LiveSettingsFollowTheStore) {
  LiveSettings live;
  const auto open = [&]() -> std::unique_ptr<config::ConfigStore> {
    auto store = config::ConfigStore::Open(options_.state_dir / "config.json");
    EXPECT_TRUE(store.ok()) << store.status();
    const absl::Status registered =
        RegisterSettings(**store, {{"limits", {{"streams", 9}}}}, live);
    EXPECT_TRUE(registered.ok()) << registered;
    return *std::move(store);
  };
  std::unique_ptr<config::ConfigStore> store = open();
  EXPECT_EQ(live.connections.Get(), 256);
  EXPECT_EQ(live.streams.Get(), 9u);
  EXPECT_EQ(live.artnet_poll.Get(), absl::Milliseconds(2500));

  ASSERT_TRUE(
      store->Patch("/limits", {{"connections", 7}, {"idle_timeout", 3}}).ok());
  ASSERT_TRUE(store->Patch("/outputs/artnet/poll_interval", 3000).ok());
  EXPECT_FALSE(store->Patch("/outputs/artnet/poll_interval", 999).ok());
  ASSERT_TRUE(store->Patch("/discovery/osc_refresh", 300).ok());
  EXPECT_EQ(live.connections.Get(), 7);
  EXPECT_EQ(live.idle.Get(), absl::Seconds(3));
  EXPECT_EQ(live.artnet_poll.Get(), absl::Seconds(3));
  EXPECT_EQ(live.osc_refresh.Get(), absl::Minutes(5));
  EXPECT_TRUE(store->PendingRestart().empty());

  live.connections.Set(1);
  store = open();  // the server starts again
  EXPECT_EQ(live.connections.Get(), 7);
}

// Each has its place in the tree, with its limits.
TEST_F(AppTest, LiveSettingsAreInTheSchema) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  const LiveSettings live;
  EXPECT_EQ(live.all.size(), 39u);
  for (const config::LiveParam* param : live.all) {
    const std::string path = absl::StrCat(param->node(), "/", param->key());
    const auto schema = (*app)->store().Schema(path);
    ASSERT_TRUE(schema.ok()) << path;
    EXPECT_EQ(*schema, param->Schema()) << path;
    EXPECT_FALSE(schema->contains("x-restart")) << path;
  }
}

TEST_F(AppTest, AddressesAreCheckedWhenSaved) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  config::ConfigStore& store = (*app)->store();
  const auto codes = [&store](std::string_view path,
                              const config::Json& value) {
    return Codes(store.Patch(path, value).status());
  };
  using testing::ElementsAre;
  using testing::IsEmpty;
  EXPECT_THAT(
      codes("/outputs/wsc/peers", {"[fe80::1]:4516", "desk.local:4516"}),
      IsEmpty());
  EXPECT_THAT(codes("/outputs/wsc/peers", {"10.0.0.256:4516"}),
              ElementsAre("bad_address"));
  EXPECT_THAT(codes("/outputs/wsc/next", "ws://[fe80::1]:4515"), IsEmpty());
  EXPECT_THAT(codes("/outputs/wsc/next", "ws://desk:0"),
              ElementsAre("bad_address"));
  EXPECT_THAT(codes("/outputs/rdm/rdmnet_broker", "10.0.0.5:8888"), IsEmpty());
  EXPECT_THAT(codes("/outputs/rdm/rdmnet_broker", "[fe80::1]:8888"),
              ElementsAre("bad_address"));
  for (const char* address :
       {"", "10.0.0.5", "::1", "fe80::1%eth0", "localhost"}) {
    EXPECT_THAT(codes("/server/bind_address", address), IsEmpty()) << address;
  }
  for (const char* text : {"stage", "10.0.0.256", "10.0.0.5:4515", "[::1]"}) {
    EXPECT_THAT(codes("/server/bind_address", text), ElementsAre("bad_address"))
        << text;
  }
}

TEST_F(AppTest, MidiSettingsAreCheckedWhenSaved) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  config::ConfigStore& store = (*app)->store();
  using testing::ElementsAre;
  const auto ports = [&store](const config::Json& value) {
    return Codes(store.Patch("/outputs/midi/ports", value).status());
  };
  EXPECT_THAT(ports({{"0", "Synth"}, {"255", "Desk"}}), testing::IsEmpty());
  EXPECT_THAT(ports({{"256", "Desk"}}), ElementsAre("bad_port_number"));
  EXPECT_THAT(ports({{"01", "Desk"}}), ElementsAre("bad_port_number"));
  EXPECT_THAT(ports({{"one", "Desk"}}), ElementsAre("bad_port_number"));
  EXPECT_THAT(ports({{"1", ""}}), ElementsAre("minLength"));

  const auto codes = [&store](config::Json entry, const config::Json& changes) {
    entry.merge_patch(changes);
    return Codes(store.Patch("/outputs/midi/map", config::Json::array({entry}))
                     .status());
  };
  const config::Json param = {{"address", "env.zone.INDEX.density"},
                              {"message", "param"},
                              {"send", "control_change"},
                              {"channel", "{index}"},
                              {"number", 7},
                              {"on_loss", "safe_value"},
                              {"safe_value", 0}};
  EXPECT_THAT(codes(param, config::Json::object()), testing::IsEmpty());
  EXPECT_THAT(codes(param, {{"address", "zone"}}), ElementsAre("bad_address"));
  EXPECT_THAT(codes(param, {{"number", "{index}"}}), ElementsAre("bad_index"));
  EXPECT_THAT(codes(param, {{"number", nullptr}}), ElementsAre("bad_number"));
  EXPECT_THAT(codes(param, {{"number", 128}}), ElementsAre("maximum"));
  EXPECT_THAT(codes(param, {{"channel", "1"}}), ElementsAre("bad_channel"));
  EXPECT_THAT(codes(param, {{"channel", 0}}), ElementsAre("minimum"));
  EXPECT_THAT(codes(param, {{"value", 1}}), ElementsAre("wrong_message"));
  EXPECT_THAT(codes(param, {{"send", "program_change"}}),
              ElementsAre("wrong_message"));
  EXPECT_THAT(codes(param, {{"on_loss", nullptr}, {"safe_value", nullptr}}),
              ElementsAre("no_loss_action"));  // F-29
  EXPECT_THAT(codes(param, {{"safe_value", nullptr}}),
              ElementsAre("bad_safe_value"));

  const config::Json note = {{"address", "lighting.cue.INDEX"},
                             {"message", "cue"},
                             {"action", "start"},
                             {"send", "note"},
                             {"number", "{index}"}};
  EXPECT_THAT(codes(note, config::Json::object()), testing::IsEmpty());
  EXPECT_THAT(codes(note, {{"action", nullptr}}), ElementsAre("no_action"));
  EXPECT_THAT(codes(note, {{"cue", "1"}}), ElementsAre("wrong_message"));
  const config::Json msc = {{"address", "lighting.group.INDEX.cue.INDEX"},
                            {"message", "cue"},
                            {"send", "msc"},
                            {"list", "{index}"},
                            {"cue", "{index}.5"}};
  EXPECT_THAT(codes(msc, config::Json::object()), testing::IsEmpty());
  EXPECT_THAT(codes(msc, {{"cue", "A{index}"}}), ElementsAre("bad_cue"));
  EXPECT_THAT(codes(msc, {{"cue", nullptr}}), ElementsAre("bad_cue"));
  EXPECT_THAT(codes(msc, {{"list", "{index}.{index}"}}),
              ElementsAre("bad_index"));
  EXPECT_THAT(codes(msc, {{"message", "param"}}), ElementsAre("wrong_message"));
  EXPECT_THAT(codes(msc, {{"channel", 1}}), ElementsAre("wrong_message"));
  EXPECT_EQ(store.PendingRestart().size(), 2u);
}

TEST_F(AppTest, FeedbackSettingsAreCheckedWhenSaved) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  config::ConfigStore& store = (*app)->store();
  using testing::ElementsAre;
  const auto route = [&store](const config::Json& entry) {
    return Codes(
        store.Patch("/feedback/routes", config::Json::array({entry})).status());
  };
  EXPECT_THAT(route({{"source", "midi"},
                     {"address", "audio.track.INDEX.level"},
                     {"sessions", {"10.0.0.1", "fe80::1"}}}),
              testing::IsEmpty());
  EXPECT_THAT(route({{"sessions", config::Json::array()}}), testing::IsEmpty());
  EXPECT_THAT(route({{"source", "midi"}}), ElementsAre("required"));
  EXPECT_THAT(route({{"address", "x"}, {"sessions", {"desk"}}}),
              ElementsAre("bad_address", "bad_session"));
  EXPECT_THAT(
      Codes(store.Patch("/inputs/midi/ports", {{"256", "Desk"}}).status()),
      ElementsAre("bad_port_number"));
  EXPECT_TRUE(store.Patch("/inputs/osc/port", 9000).ok());
}

TEST_F(AppTest, RunReturnsAtOnceWhenStopWasAlreadyRequested) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  stop.request_stop();
  EXPECT_TRUE((*app)->Run(stop.get_token()).ok());
}

// Version 0.4.8 and before had the units in the names.
TEST_F(AppTest, ReadsSettingsSavedWithUnitsInTheirNames) {
  std::filesystem::create_directories(options_.state_dir);
  std::ofstream(options_.state_dir / "config.json") << R"({
      "limits": {"idle_s": 20, "next_hop_silence_s": 6, "osc_path_bytes": 99},
      "discovery": {"osc_refresh_s": 61, "osc_timeout_ms": 2001},
      "outputs": {
        "artnet": {"poll_ms": 2600, "max_rate_hz": 30, "min_rate_hz": 2,
                   "universes": {"7": {"max_rate_hz": 20}}}},
      "usb_dmx": {"devices": {"EN1": {"rdm_timeout_ms": 50}}}})";
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  const auto stored =
      (*app)->store().Get("", config::ConfigStore::Layer::kStored);
  EXPECT_EQ(stored.value(), config::Json::parse(R"({
      "limits": {"idle_timeout": 20, "next_hop_silence": 6,
                 "osc_path_length": 99},
      "discovery": {"osc_refresh": 61, "osc_timeout": 2001},
      "outputs": {
        "artnet": {"poll_interval": 2600, "max_rate": 30, "min_rate": 2,
                   "universes": {"7": {"max_rate": 20}}}},
      "usb_dmx": {"devices": {"EN1": {"rdm_timeout": 50}}}})"));
}

// The USB output has no `merge` of its own.
TEST_F(AppTest, RangesSayHowTheOtherChannelsMerge) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  const auto text = [&](std::string_view path) {
    return (*app)
        ->store()
        .Schema(path)
        .value()["description"]
        .get<std::string>();
  };
  EXPECT_THAT(text("/outputs/sacn/ranges"),
              testing::HasSubstr("every range merge as `merge` says and hold"));
  EXPECT_THAT(text("/outputs/dmx512/ranges"),
              testing::HasSubstr("every range merge htp and hold"));
}

TEST_F(AppTest, RunReturnsWhenStopIsRequestedFromAnotherThread) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  std::stop_source stop;
  std::jthread stopper([&stop] { stop.request_stop(); });
  EXPECT_TRUE((*app)->Run(stop.get_token()).ok());
}

// Runs the app on a thread until the test ends.
class RunningApp {
 public:
  explicit RunningApp(App& app)
      : app_(app), thread_([this] { result_ = app_.Run(stop_.get_token()); }) {}
  ~RunningApp() { Stop().IgnoreError(); }

  absl::Status Stop() {
    stop_.request_stop();
    if (thread_.joinable()) thread_.join();
    return result_;
  }

  // Waits up to 10 s for generation `n`.
  bool WaitForGeneration(uint64_t n) {
    for (int i = 0; i < 1000 && app_.generation() < n; ++i) {
      absl::SleepFor(absl::Milliseconds(10));
    }
    return app_.generation() >= n;
  }

 private:
  App& app_;
  std::stop_source stop_;
  absl::Status result_;
  std::thread thread_;
};

// The texts of `schema` that people read; `gaps` gets the paths of values
// without a description.
void Texts(const config::Json& schema, const std::string& path,
           std::set<std::string>& texts, std::vector<std::string>& gaps) {
  if (schema.contains("title")) texts.insert(schema["title"]);
  if (schema.contains("description")) {
    texts.insert(schema["description"]);
  } else if (!schema.contains("properties")) {
    gaps.push_back(path);
  }
  if (schema.contains("properties")) {
    for (const auto& [key, member] : schema["properties"].items()) {
      Texts(member, absl::StrCat(path, "/", key), texts, gaps);
    }
  }
  for (const char* keyword : {"items", "additionalProperties"}) {
    if (schema.contains(keyword) && schema[keyword].is_object()) {
      Texts(schema[keyword], path + "/*", texts, gaps);
    }
  }
}

// Every value of the three trees has a description, and each language of
// src/api/texts has all titles and descriptions, and none that is unused.
TEST_F(AppTest, EveryTextOfTheSchemasIsTranslated) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  RunningApp running(**app);
  ASSERT_TRUE(running.WaitForGeneration(1));
  std::set<std::string> texts;
  std::vector<std::string> gaps;
  for (config::Json schema :
       {(*app)->store().Schema("").value(), (*app)->state().Schema("").value(),
        (*app)->info().Schema("").value()}) {
    AddTexts(schema, "en");
    Texts(schema, "", texts, gaps);
  }
  EXPECT_THAT(gaps, testing::IsEmpty());
  EXPECT_THAT(AllTranslations(), testing::Not(testing::IsEmpty()));
  for (const auto& [language, translations] : AllTranslations()) {
    for (const std::string& text : texts) {
      EXPECT_TRUE(translations.contains(text)) << language << ": " << text;
    }
    for (const auto& [text, translation] : translations) {
      EXPECT_TRUE(texts.contains(text)) << language << " unused: " << text;
      EXPECT_FALSE(translation.empty()) << language << ": " << text;
    }
  }
}

// Every value of the running server's info tree is in its schema.
TEST_F(AppTest, InfoSchemasDescribeTheirValues) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  RunningApp running(**app);
  ASSERT_TRUE(running.WaitForGeneration(1));
  // One setting that waits for a restart.
  ASSERT_TRUE(
      (*app)->store().Patch("/outputs/sacn/merge", config::Json("ltp")).ok());
  const config::Json info = (*app)->info().Get("").value();
  EXPECT_EQ(info["config"]["pending_restart"].size(), 1u);
  for (const config::ValueError& error :
       config::CheckSchema((*app)->info().Schema("").value(), info, "")) {
    ADD_FAILURE() << error.path << ": " << error.message;
  }
}

TEST_F(AppTest, RestartBuildsANewGenerationFromTheSavedSettings) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  RunningApp running(**app);
  ASSERT_TRUE(running.WaitForGeneration(1));

  ASSERT_TRUE((*app)->store().Patch("/outputs/artnet/sync", true).ok());
  EXPECT_EQ((*app)->info().Get("/config/pending_restart").value().size(), 1u);
  EXPECT_EQ((*app)->RequestRestart(),
            config::Json({{"generation", 2}, {"api_restart", false}}));
  ASSERT_TRUE(running.WaitForGeneration(2));

  EXPECT_TRUE((*app)->info().Get("/config/pending_restart").value().empty());
  EXPECT_EQ((*app)->info().Get("/server/last_restart").value(), nullptr);
  EXPECT_TRUE((*app)->info().Get("/sessions").ok());  // the new generation's
  EXPECT_TRUE(running.Stop().ok());
}

TEST_F(AppTest, RatesAreCheckedWhenSavedAndNeedNoRestart) {
  auto opened = config::ConfigStore::Open(options_.state_dir / "config.json");
  ASSERT_TRUE(opened.ok()) << opened.status();
  config::ConfigStore& store = **opened;
  LiveSettings live;
  ASSERT_TRUE(RegisterSettings(store, config::Json::object(), live).ok());
  using testing::ElementsAre;
  struct Rates {
    std::string_view output;
    const config::RateParam& max;
    const config::RateParam& min;
  };
  for (const Rates& rates :
       {Rates{"sacn", live.sacn_max_rate, live.sacn_min_rate},
        Rates{"artnet", live.artnet_max_rate, live.artnet_min_rate},
        Rates{"dmx512", live.dmx512_max_rate, live.dmx512_min_rate}}) {
    const auto patch = [&](const config::Json& value) {
      return store.Patch(absl::StrCat("/outputs/", rates.output), value)
          .status();
    };
    EXPECT_EQ(rates.max.Get(), absl::Seconds(1) / 44);
    EXPECT_EQ(rates.min.Get(), absl::Seconds(1));
    EXPECT_THAT(Codes(patch({{"max_rate", 45}})), ElementsAre("maximum"));
    EXPECT_THAT(Codes(patch({{"min_rate", 0}})), ElementsAre("minimum"));
    EXPECT_THAT(Codes(patch({{"max_rate", 10}, {"min_rate", 11}})),
                ElementsAre("min_above_max"));
    EXPECT_TRUE(patch({{"max_rate", 20}, {"min_rate", 2}}).ok());
    EXPECT_EQ(rates.max.Get(), absl::Milliseconds(50));
    EXPECT_EQ(rates.min.Get(), absl::Milliseconds(500));
  }
  EXPECT_THAT(Codes(store.Patch("/outputs/osc/max_rate", 1001).status()),
              ElementsAre("maximum"));
  EXPECT_EQ(live.osc_max_rate.Get(), absl::Milliseconds(4));
  ASSERT_TRUE(store.Patch("/outputs/osc/max_rate", 50).ok());
  ASSERT_TRUE(store.Patch("/outputs/midi/max_rate", 25).ok());
  EXPECT_EQ(live.osc_max_rate.Get(), absl::Milliseconds(20));
  EXPECT_EQ(live.midi_max_rate.Get(), absl::Milliseconds(40));
  for (const std::string_view output : {"/outputs/osc", "/outputs/midi"}) {
    const auto patch = [&](const config::Json& value) {
      return store.Patch(output, value).status();
    };
    EXPECT_THAT(Codes(patch({{"max_rate", 10}, {"min_rate", 11}})),
                ElementsAre("min_above_max"));
    EXPECT_TRUE(patch({{"max_rate", 0}, {"min_rate", 2}}).ok());
  }
  EXPECT_EQ(live.osc_max_rate.Get(), absl::ZeroDuration());  // no limit
  EXPECT_EQ(live.midi_min_rate.Get(), absl::Milliseconds(500));
  for (const std::string_view bad : {"10.0.0.5", "10.0.0.5:0", "desk:8000"}) {
    EXPECT_THAT(Codes(store
                          .Patch("/outputs/osc/targets",
                                 {{std::string(bad), {{"bundle", true}}}})
                          .status()),
                ElementsAre("bad_target"))
        << bad;
  }
  EXPECT_TRUE(store
                  .Patch("/outputs/osc/targets",
                         {{"10.0.0.5:8000", {{"bundle", true}}}})
                  .ok());
  EXPECT_TRUE(store.PendingRestart().empty());
}

TEST_F(AppTest, UniverseMapsAreCheckedWhenSaved) {
  auto opened = config::ConfigStore::Open(options_.state_dir / "config.json");
  ASSERT_TRUE(opened.ok()) << opened.status();
  config::ConfigStore& store = **opened;
  LiveSettings live;
  ASSERT_TRUE(RegisterSettings(store, config::Json::object(), live).ok());
  using testing::ElementsAre;
  for (const auto& [at, beyond, last] :
       {std::tuple<std::string_view, std::string, int>{"/outputs/sacn/send_as",
                                                       "64000", 63999},
        {"/outputs/artnet/send_as", "32768", 32767}}) {
    const auto patch = [&](const config::Json& value) {
      return store.Patch(at, value).status();
    };
    EXPECT_THAT(Codes(patch({{beyond, 1}})), ElementsAre("bad_universe"));
    EXPECT_THAT(Codes(patch({{"1", last + 1}})), ElementsAre("maximum"));
    EXPECT_THAT(Codes(patch({{"1", 5}, {"2", 5}})), ElementsAre("same_number"));
    EXPECT_TRUE(patch({{"1", 2}, {"2", 1}}).ok());  // they change places
  }
  EXPECT_EQ(store.PendingRestart().size(), 2u);
}

TEST_F(AppTest, SettingsOfAUniverseAreCheckedWhenSavedAndNeedNoRestart) {
  auto opened = config::ConfigStore::Open(options_.state_dir / "config.json");
  ASSERT_TRUE(opened.ok()) << opened.status();
  config::ConfigStore& store = **opened;
  LiveSettings live;
  ASSERT_TRUE(RegisterSettings(store, config::Json::object(), live).ok());
  using testing::ElementsAre;
  const auto patch = [&](std::string_view path, const config::Json& value) {
    return store.Patch(path, value).status();
  };
  const auto max = [](UniverseSettings& rates, uint16_t universe) {
    return rates.Of(universe).rates.min_send_interval.Get();
  };
  for (const auto& [output, rates, beyond] :
       {std::tuple<std::string_view, UniverseSettings*, std::string_view>{
            "sacn", &live.sacn_universes, "64000"},
        {"artnet", &live.artnet_universes, "32768"},
        {"dmx512", &live.dmx512_universes, "65536"}}) {
    const std::string node = absl::StrCat("/outputs/", output);
    const std::string at = absl::StrCat(node, "/universes");
    EXPECT_THAT(Codes(patch(at, {{std::string(beyond), {{"max_rate", 9}}}})),
                ElementsAre("bad_universe"));
    EXPECT_THAT(Codes(patch(at, {{"3", {{"max_rate", 45}}}})),
                ElementsAre("maximum"));
    // Each against the output's other rate, too.
    const absl::Status above =
        patch(at, {{"3", {{"max_rate", 5}, {"min_rate", 6}}}});
    EXPECT_THAT(Codes(above), ElementsAre("min_above_max"));
    EXPECT_EQ(config::ErrorDocument(above)["error"]["details"][0]["path"],
              absl::StrCat(at, "/3"));
    ASSERT_TRUE(patch(at, {{"3", {{"min_rate", 10}}}}).ok());
    EXPECT_THAT(Codes(patch(node, {{"max_rate", 9}})),
                ElementsAre("min_above_max"));

    ASSERT_TRUE(patch(at, {{"3", {{"max_rate", 20}}}}).ok());
    EXPECT_EQ(max(*rates, 3), absl::Milliseconds(50));
    EXPECT_EQ(max(*rates, 4), absl::Seconds(1) / 44);
    ASSERT_TRUE(patch(at, {{"3", {{"partial_dmx", true}}}}).ok());
    EXPECT_TRUE(rates->Of(3).partial_dmx.Get());
    EXPECT_FALSE(rates->Of(4).partial_dmx.Get());
    ASSERT_TRUE(patch(node, {{"partial_dmx", true}}).ok());
    EXPECT_TRUE(rates->Of(4).partial_dmx.Get());
    ASSERT_TRUE(patch(at, {{"3", nullptr}}).ok());
    EXPECT_EQ(max(*rates, 3), absl::Seconds(1) / 44);
  }
  EXPECT_TRUE(store.PendingRestart().empty());
}

TEST_F(AppTest, RangeTablesApplyAtTheNextRestart) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  RunningApp running(**app);
  ASSERT_TRUE(running.WaitForGeneration(1));
  const ChannelRange motor = {.first = 2,
                              .last = 2,
                              .merge = ChannelRange::Merge::kExclusive,
                              .on_loss = RangeLoss::kHold,
                              .safe_value = {}};
  ASSERT_TRUE((*app)
                  ->store()
                  .Patch("/outputs/artnet/ranges", {{"3",
                                                     {{{"first", 2},
                                                       {"last", 2},
                                                       {"merge", "exclusive"},
                                                       {"on_loss", "hold"}}}}})
                  .ok());
  (*app)->RequestRestart();
  ASSERT_TRUE(running.WaitForGeneration(2));
  EXPECT_TRUE(running.Stop().ok());
  EXPECT_THAT((*app)->settings().artnet_ranges.at(3),
              testing::ElementsAre(motor));
}

// The server ends the sessions itself when a start fails: no console is lost,
// so nothing is locked (D-49).
TEST_F(AppTest, AFailedStartLocksNothing) {
  uint16_t port = 0;
  {
    asio::io_context io;
    port =
        asio::ip::tcp::acceptor(io, {asio::ip::make_address_v4("127.0.0.1"), 0})
            .local_endpoint()
            .port();
  }
  options_.cfg_flags["server"]["port"] = port;
  options_.cfg_flags["outputs"]["sacn"]["ranges"]["1"] = {
      {{"first", 1}, {"last", 4}, {"merge", "exclusive"}, {"on_loss", "hold"}}};
  options_.start_retry = absl::ZeroDuration();
  auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  // In the way of the server's own node, and while it is read the start waits
  // to add nodes, with the WebSocket port open already.
  absl::Notification reading;
  absl::Notification sent;
  ASSERT_TRUE((*app)
                  ->state()
                  .Register({.path = "/outputs/dmx512",
                             .schema = config::Json::object(),
                             .get =
                                 [&] {
                                   if (!reading.HasBeenNotified()) {
                                     reading.Notify();
                                     sent.WaitForNotificationWithTimeout(
                                         absl::Seconds(10));
                                   }
                                   return config::Json();
                                 }})
                  .ok());
  std::thread reader(
      [&] { EXPECT_TRUE((*app)->state().Get("/outputs/dmx512").ok()); });
  reading.WaitForNotification();
  // The client below runs while the server starts, and libdatachannel's logger
  // is to be set before both.
  {
    asio::thread_pool threads(1);
    const SystemClock clock;
    FramePool pool(clock);
    ASSERT_TRUE(WsServer::Create({.port = 0, .bind_address = "127.0.0.1"},
                                 threads.get_executor(), nullptr, pool, clock)
                    .ok());
  }
  absl::Status result;
  std::thread server([&] { result = (*app)->Run({}); });

  std::atomic<bool> open = false;
  std::atomic<bool> answered = false;
  std::unique_ptr<WsClient> client;
  for (int i = 0; i < 500 && !open; ++i) {
    client = *WsClient::Open(
        absl::StrCat("ws://127.0.0.1:", port, "/ws"),
        {.on_open = [&] { open = true; },
         .on_message = [&](const std::vector<uint8_t>&) { answered = true; },
         .on_closed = [](std::string_view) {}});
    for (int k = 0; k < 10 && !open; ++k) {
      absl::SleepFor(absl::Milliseconds(2));
    }
  }
  ASSERT_TRUE(open);
  // To a port where nobody listens; the ACK says that the output has it.
  const std::array<uint8_t, 6> nobody = {127, 0, 0, 1, 0, 9};
  const std::array<uint8_t, 4> levels = {77, 77, 77, 77};
  client->Send(EncodeOrDie(
      {.header = {.flags = wsc::flags::kTransport | wsc::flags::kGateway |
                           wsc::flags::kAck,
                  .id = 1},
       .transport = wsc::TransportDescriptor{.protocol = wsc::Protocol::kSacn,
                                             .iface = wsc::Iface::kUdp,
                                             .addr_type = wsc::AddrType::kIpv4,
                                             .addr_data = nobody,
                                             .params = {}},
       .body = wsc::StreamChannels{
           .universe = 1, .start_channel = 1, .values = levels}}));
  for (int i = 0; i < 1000 && !answered; ++i) {
    absl::SleepFor(absl::Milliseconds(5));
  }
  EXPECT_TRUE(answered);
  sent.Notify();
  reader.join();
  server.join();
  EXPECT_FALSE(result.ok());
  client.reset();
  app->reset();  // writes the locks

  std::ifstream file(options_.state_dir / "locks.json");
  const std::string locks((std::istreambuf_iterator<char>(file)), {});
  EXPECT_THAT(locks, testing::AnyOf("", "[]"));
}

TEST_F(AppTest, SettingsThatCannotStartFallBackToTheLastThatWorked) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  RunningApp running(**app);
  ASSERT_TRUE(running.WaitForGeneration(1));

  // TEST-NET-1: no interface has it, so nothing can listen there.
  ASSERT_TRUE((*app)->store().Patch("/server/bind_address", "192.0.2.1").ok());
  EXPECT_EQ((*app)->RequestRestart()["api_restart"], true);
  ASSERT_TRUE(running.WaitForGeneration(2));

  const config::Json server = (*app)->info().Get("/server").value();
  ASSERT_TRUE(server["last_restart"].is_object()) << server.dump();
  EXPECT_FALSE(server["last_restart"]["error"].get<std::string>().empty());
  // Still the old address, so the saved one is still pending.
  const config::Json pending =
      (*app)->info().Get("/config/pending_restart").value();
  ASSERT_EQ(pending.size(), 1u);
  EXPECT_EQ(pending[0]["running"], "127.0.0.1");
  EXPECT_EQ((*app)->info().Get("/config/api_restart").value(), true);
  EXPECT_TRUE(running.Stop().ok());
}

// After a reboot nothing has worked yet: the defaults and the command line
// start instead of the saved settings, so a bad value cannot lock out.
TEST_F(AppTest, SavedSettingsThatCannotStartFallBackToTheCommandLine) {
  {
    const auto app = App::Create(options_);
    ASSERT_TRUE(app.ok()) << app.status();
    ASSERT_TRUE(
        (*app)->store().Patch("/server/bind_address", "192.0.2.1").ok());
  }
  options_.start_retry = absl::ZeroDuration();
  const auto app = App::Create(options_);  // the reboot
  ASSERT_TRUE(app.ok()) << app.status();
  RunningApp running(**app);
  ASSERT_TRUE(running.WaitForGeneration(1));
  EXPECT_EQ((*app)->settings().bind_address, "127.0.0.1");
  const config::Json server = (*app)->info().Get("/server").value();
  ASSERT_TRUE(server["last_restart"].is_object()) << server.dump();
  EXPECT_FALSE(server["last_restart"]["error"].get<std::string>().empty());
  EXPECT_TRUE(running.Stop().ok());
}

// At boot DHCP may be slower than the server: what the settings need comes
// a moment later.
TEST_F(AppTest, TheFirstStartWaitsForWhatTheSavedSettingsNeed) {
  asio::io_context io;
  asio::ip::tcp::acceptor busy(io, {asio::ip::make_address_v4("127.0.0.1"), 0});
  const uint16_t port = busy.local_endpoint().port();
  options_.cfg_flags["server"]["api_port"] = port;
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  RunningApp running(**app);
  absl::SleepFor(absl::Milliseconds(300));
  EXPECT_EQ((*app)->generation(), 0u);
  busy.close();
  ASSERT_TRUE(running.WaitForGeneration(1));
  const config::Json server = (*app)->info().Get("/server").value();
  EXPECT_EQ(server["api_port"], port);
  EXPECT_TRUE(server["last_restart"].is_null()) << server.dump();
  EXPECT_TRUE(running.Stop().ok());
}

TEST_F(AppTest, StopsWhileTheFirstStartWaits) {
  options_.cfg_flags["server"]["bind_address"] = "192.0.2.1";
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  RunningApp running(**app);
  absl::SleepFor(absl::Milliseconds(300));
  const absl::Time start = absl::Now();
  EXPECT_TRUE(running.Stop().ok());
  EXPECT_LT(absl::Now() - start, absl::Seconds(5));
}

// The interfaces of a machine whose network changes when `moved`.
std::vector<Ipv4Interface> Loopback(bool moved) {
  return {{.name = "eth0",
           .address = {127, 0, 0, 1},
           .netmask = {255, 255, static_cast<uint8_t>(moved ? 0 : 255), 0}}};
}

// Another program takes the WebSocket port while the server restarts: a start
// that fails with settings that worked.
class AppOutageTest : public AppTest {
 protected:
  void SetUp() override {
    AppTest::SetUp();
    {
      asio::ip::tcp::acceptor free(io_, {loopback_, 0});
      port_ = free.local_endpoint().port();
    }
    options_.cfg_flags["server"]["port"] = port_;
    options_.interfaces_check = absl::Milliseconds(20);
    // Called on the thread of Run(), also when a generation starts: the
    // one before has given the port back then.
    options_.interfaces =
        [this]() -> absl::StatusOr<std::vector<Ipv4Interface>> {
      asio::error_code ec;
      if (!outage_) {
        thief_ = asio::ip::tcp::acceptor(io_);
      } else if (!thief_.is_open()) {
        if (thief_.open(asio::ip::tcp::v4(), ec) ||
            thief_.set_option(asio::socket_base::reuse_address(true), ec) ||
            thief_.bind({loopback_, port_}, ec) || thief_.listen(1, ec)) {
          thief_ = asio::ip::tcp::acceptor(io_);  // tries again
        } else {
          taken_ = true;
        }
      }
      return Loopback(false);
    };
  }

  // Restarts the server and waits until it has met the outage.
  bool LosePort(App& app) {
    outage_ = true;
    app.RequestRestart();
    for (int i = 0; i < 1000 && !taken_; ++i) {
      absl::SleepFor(absl::Milliseconds(10));
    }
    absl::SleepFor(absl::Milliseconds(200));
    return taken_;
  }

  asio::ip::address_v4 loopback_ = asio::ip::make_address_v4("127.0.0.1");
  asio::io_context io_;
  uint16_t port_ = 0;
  std::atomic<bool> outage_ = false;
  std::atomic<bool> taken_ = false;
  asio::ip::tcp::acceptor thief_{io_};  // on the thread of Run()
};

TEST_F(AppOutageTest, TriesAgainUntilTheSettingsThatWorkedStart) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  RunningApp running(**app);
  ASSERT_TRUE(running.WaitForGeneration(1));
  ASSERT_TRUE(LosePort(**app));
  EXPECT_EQ((*app)->generation(), 1u);
  EXPECT_TRUE((*app)->info().Get("/server/last_restart").value().is_object());

  outage_ = false;
  ASSERT_TRUE(running.WaitForGeneration(2));
  const config::Json server = (*app)->info().Get("/server").value();
  EXPECT_EQ(server["port"], port_);
  EXPECT_TRUE(server["last_restart"].is_null()) << server.dump();
  EXPECT_TRUE(running.Stop().ok());
}

TEST_F(AppOutageTest, StopsDuringAnOutage) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  RunningApp running(**app);
  ASSERT_TRUE(running.WaitForGeneration(1));
  ASSERT_TRUE(LosePort(**app));
  EXPECT_TRUE(running.Stop().ok());
}

// The JSON API runs on during the outage: the operator can end it.
TEST_F(AppOutageTest, ARestartDuringAnOutageTakesTheSavedSettings) {
  const auto app = App::Create(options_);
  ASSERT_TRUE(app.ok()) << app.status();
  RunningApp running(**app);
  ASSERT_TRUE(running.WaitForGeneration(1));
  ASSERT_TRUE(LosePort(**app));
  ASSERT_TRUE((*app)->store().Patch("/server/port", 0).ok());
  (*app)->RequestRestart();
  ASSERT_TRUE(running.WaitForGeneration(2));
  EXPECT_NE((*app)->info().Get("/server/port").value(), port_);
  EXPECT_TRUE(running.Stop().ok());
}

// The server booted without its saved settings, since something they need
// was missing. A change of the network may have brought it.
TEST_F(AppTest, ANetworkChangeTriesTheSavedSettingsAgain) {
  asio::io_context io;
  asio::ip::tcp::acceptor busy(io, {asio::ip::make_address_v4("127.0.0.1"), 0});
  {
    const auto app = App::Create(options_);
    ASSERT_TRUE(app.ok()) << app.status();
    config::ConfigStore& store = (*app)->store();
    ASSERT_TRUE(
        store.Patch("/server/api_port", busy.local_endpoint().port()).ok());
    ASSERT_TRUE(store.Patch("/server/max_event_streams", 7).ok());
  }
  std::atomic<bool> moved = false;
  options_.start_retry = absl::ZeroDuration();
  options_.interfaces_check = absl::Milliseconds(20);
  options_.interfaces =
      [&moved]() -> absl::StatusOr<std::vector<Ipv4Interface>> {
    return Loopback(moved);
  };
  const auto app = App::Create(options_);  // the reboot
  ASSERT_TRUE(app.ok()) << app.status();
  RunningApp running(**app);
  ASSERT_TRUE(running.WaitForGeneration(1));
  const auto last_restart = [&app] {
    return (*app)->info().Get("/server/last_restart").value();
  };
  EXPECT_TRUE(last_restart().is_object());

  moved = true;  // but the port is still taken
  ASSERT_TRUE(running.WaitForGeneration(2));
  EXPECT_TRUE(last_restart().is_object());

  busy.close();
  moved = false;
  ASSERT_TRUE(running.WaitForGeneration(3));
  EXPECT_TRUE(last_restart().is_null());
  EXPECT_TRUE(running.Stop().ok());
  EXPECT_EQ((*app)->settings().max_event_streams, 7);
}

}  // namespace
}  // namespace wsc_server

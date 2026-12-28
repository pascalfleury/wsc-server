#include "src/config/config_store.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/common/config_error.h"

namespace wsc_server::config {
namespace {

using ::testing::ElementsAre;
using ::testing::HasSubstr;
using ::testing::IsEmpty;
using Layer = ConfigStore::Layer;

const Json kArtNetSchema = Json::parse(R"({
  "type": "object",
  "additionalProperties": false,
  "properties": {
    "merge": {"type": "string", "enum": ["htp", "ltp"]},
    "sync": {"type": "boolean"}
  }})");
const Json kServerSchema = Json::parse(R"({
  "type": "object",
  "additionalProperties": false,
  "properties": {
    "name": {"type": "string", "maxLength": 63},
    "api_port": {"type": "integer", "minimum": 0, "maximum": 65535,
                 "x-restart-api": true}
  }})");

class ConfigStoreTest : public testing::Test {
 protected:
  void SetUp() override {
    const auto* info = testing::UnitTest::GetInstance()->current_test_info();
    dir_ = std::filesystem::path(testing::TempDir()) /
           (std::string("wsc_config_") + info->name());
    std::filesystem::remove_all(dir_, ignored_);
  }
  void TearDown() override { std::filesystem::remove_all(dir_, ignored_); }

  // A store with the Art-Net and server nodes; `--artnet_sync` set on the
  // command line.
  std::unique_ptr<ConfigStore> OpenStore() {
    absl::StatusOr<std::unique_ptr<ConfigStore>> store =
        ConfigStore::Open(file());
    EXPECT_TRUE(store.ok()) << store.status();
    if (!store.ok()) return nullptr;
    EXPECT_TRUE((*store)
                    ->Register({.path = "/outputs/artnet",
                                .schema = kArtNetSchema,
                                .defaults = {{"merge", "htp"}, {"sync", false}},
                                .check = nullptr,
                                .apply =
                                    [this](const Json& subtree) {
                                      applied_.push_back(subtree);
                                    }},
                               {{"sync", true}})
                    .ok());
    EXPECT_TRUE(
        (*store)
            ->Register({.path = "/server",
                        .schema = kServerSchema,
                        .defaults = {{"name", "host"}, {"api_port", 4516}},
                        .check = nullptr,
                        .apply = nullptr})
            .ok());
    return *std::move(store);
  }

  [[nodiscard]] std::filesystem::path file() const {
    return dir_ / "config.json";
  }
  [[nodiscard]] Json Saved() const {
    std::ifstream in(file());
    return Json::parse(in, nullptr, false);
  }

  std::filesystem::path dir_;
  std::error_code ignored_;
  std::vector<Json> applied_;
};

TEST_F(ConfigStoreTest, StoredOverridesFlagsOverrideDefaults) {
  const auto store = OpenStore();
  EXPECT_EQ(store->Get("/outputs/artnet").value(),
            Json({{"merge", "htp"}, {"sync", true}}));
  ASSERT_TRUE(store->Patch("/outputs/artnet", {{"sync", false}}).ok());
  EXPECT_EQ(store->Get("/outputs/artnet/sync").value(), false);

  // Every layer stays readable; sparse layers give null where unset.
  EXPECT_EQ(store->Get("/outputs/artnet/sync", Layer::kFlags).value(), true);
  EXPECT_EQ(store->Get("/outputs/artnet/sync", Layer::kStored).value(), false);
  EXPECT_EQ(store->Get("/outputs/artnet/sync", Layer::kDefaults).value(),
            false);
  EXPECT_EQ(store->Get("/outputs/artnet/merge", Layer::kStored).value(),
            nullptr);
  EXPECT_EQ(store->Get("").value()["server"]["name"], "host");
}

TEST_F(ConfigStoreTest, PatchSavesAppliesAndReportsTheChange) {
  const auto store = OpenStore();
  std::vector<ConfigStore::Change> changes;
  const int listener = store->OnChange(
      [&changes](const ConfigStore::Change& c) { changes.push_back(c); });
  const uint64_t before = store->revision();

  const absl::StatusOr<uint64_t> revision =
      store->Patch("", {{"outputs", {{"artnet", {{"merge", "ltp"}}}}}});
  ASSERT_TRUE(revision.ok()) << revision.status();
  EXPECT_EQ(*revision, before + 1);
  EXPECT_EQ(Saved(), Json({{"outputs", {{"artnet", {{"merge", "ltp"}}}}}}));
  EXPECT_THAT(applied_, ElementsAre(Json({{"merge", "ltp"}, {"sync", true}})));
  ASSERT_EQ(changes.size(), 1u);
  EXPECT_EQ(changes[0].path, "/outputs/artnet");
  EXPECT_EQ(changes[0].patch, Json({{"merge", "ltp"}}));
  EXPECT_EQ(changes[0].revision, *revision);

  // A removed listener hears no more changes.
  store->RemoveOnChange(listener);
  ASSERT_TRUE(store->Patch("/outputs/artnet/sync", false).ok());
  EXPECT_EQ(changes.size(), 1u);

  // Reopened, the store reads the saved layer back.
  const auto reopened = OpenStore();
  EXPECT_EQ(reopened->Get("/outputs/artnet/merge").value(), "ltp");
}

TEST_F(ConfigStoreTest, NothingChangesWhenAnyValueIsRejected) {
  const auto store = OpenStore();
  const uint64_t before = store->revision();
  const absl::StatusOr<uint64_t> result =
      store->Patch("", {{"outputs", {{"artnet", {{"merge", "xtp"}}}}},
                        {"server", {{"name", "ok"}, {"api_port", 70000}}}});
  ASSERT_FALSE(result.ok());
  const Json error = ErrorDocument(result.status())["error"];
  EXPECT_EQ(error["code"], "validation_failed");
  EXPECT_EQ(error["params"]["count"], 2);
  EXPECT_EQ(error["details"][0]["path"], "/outputs/artnet/merge");
  EXPECT_EQ(error["details"][0]["code"], "enum");
  EXPECT_EQ(error["details"][1]["path"], "/server/api_port");
  EXPECT_EQ(error["details"][1]["code"], "maximum");

  EXPECT_EQ(store->revision(), before);
  EXPECT_EQ(store->Get("/server/name").value(), "host");
  EXPECT_FALSE(std::filesystem::exists(file()));
  EXPECT_THAT(applied_, IsEmpty());
}

TEST_F(ConfigStoreTest, RejectsUnknownKeysAndPaths) {
  const auto store = OpenStore();
  const absl::StatusOr<uint64_t> unknown_key =
      store->Patch("/outputs", {{"kinet", {{"x", 1}}}});
  ASSERT_FALSE(unknown_key.ok());
  const Json error = ErrorDocument(unknown_key.status())["error"];
  EXPECT_EQ(error["details"][0]["code"], "additionalProperties");
  EXPECT_EQ(error["details"][0]["path"], "/outputs");
  EXPECT_EQ(error["details"][0]["params"]["key"], "kinet");

  EXPECT_EQ(ErrorCode(store->Patch("/nope", {{"x", 1}}).status()), "not_found");
  EXPECT_EQ(ErrorCode(store->Get("/outputs/kinet").status()), "not_found");
  EXPECT_EQ(ErrorCode(store->Get("bad pointer").status()), "not_found");
  EXPECT_EQ(ErrorCode(store->Patch("/outputs", 5).status()),
            "validation_failed");
}

TEST_F(ConfigStoreTest, NullRemovesTheStoredValue) {
  const auto store = OpenStore();
  ASSERT_TRUE(store->Patch("/outputs/artnet/sync", false).ok());
  EXPECT_EQ(store->Get("/outputs/artnet/sync").value(), false);
  ASSERT_TRUE(store->Patch("/outputs/artnet", {{"sync", nullptr}}).ok());
  EXPECT_EQ(store->Get("/outputs/artnet/sync").value(), true);  // the flag
  EXPECT_EQ(Saved(), Json::object());
}

TEST_F(ConfigStoreTest, StaleRevisionIsRejected) {
  const auto store = OpenStore();
  const uint64_t seen = store->revision();
  ASSERT_TRUE(store->Patch("/server/name", "a", seen).ok());
  const absl::StatusOr<uint64_t> stale =
      store->Patch("/server/name", "b", seen);
  ASSERT_FALSE(stale.ok());
  const Json error = ErrorDocument(stale.status())["error"];
  EXPECT_EQ(error["code"], "stale_revision");
  EXPECT_EQ(error["params"], Json({{"expected", seen}, {"actual", seen + 1}}));
  EXPECT_EQ(store->Get("/server/name").value(), "a");
}

// The process starts again, and as many changes follow as before.
TEST_F(ConfigStoreTest, ARevisionOfAnEarlierProcessIsStale) {
  uint64_t seen = 0;
  {
    const auto store = OpenStore();
    seen = store->Patch("/server/name", "a").value();
  }
  const auto store = OpenStore();
  ASSERT_TRUE(store->Patch("/server/name", "b").ok());
  EXPECT_EQ(ErrorCode(store->Patch("/server/name", "c", seen).status()),
            "stale_revision");
  EXPECT_EQ(store->Get("/server/name").value(), "b");
}

TEST_F(ConfigStoreTest, UnchangedPatchKeepsTheRevision) {
  const auto store = OpenStore();
  ASSERT_TRUE(store->Patch("/server/name", "a").ok());
  const uint64_t revision = store->revision();
  EXPECT_EQ(store->Patch("/server/name", "a").value(), revision);
}

TEST_F(ConfigStoreTest, ListsRestartValuesThatDifferFromTheRunningOnes) {
  const auto store = OpenStore();
  EXPECT_THAT(store->PendingRestart(), IsEmpty());
  ASSERT_TRUE(store->Patch("/server/api_port", 0).ok());
  EXPECT_EQ(store->PendingRestart(),
            Json::parse(R"([{"path": "/server/api_port", "saved": 0,
                             "running": 4516, "api": true}])"));
  // Restarted with the saved values: nothing pending.
  store->SetRunning(store->Get("").value());
  EXPECT_THAT(store->PendingRestart(), IsEmpty());
  ASSERT_TRUE(store->Patch("/server/api_port", nullptr).ok());
  EXPECT_EQ(store->PendingRestart()[0]["running"], 0);
}

TEST_F(ConfigStoreTest, DropsAStoredSubtreeThatNoLongerFits) {
  std::filesystem::create_directories(dir_);
  std::ofstream(file()) << R"({"outputs": {"artnet": {"merge": "xtp"}},
                               "server": {"name": "kept"}})";
  const auto store = OpenStore();
  EXPECT_EQ(store->Get("/outputs/artnet/merge").value(), "htp");
  EXPECT_EQ(store->Get("/server/name").value(), "kept");
}

TEST_F(ConfigStoreTest, KeepsACopyOfTheFileBeforeDroppedValuesLeaveIt) {
  const std::string before = R"({"outputs": {"artnet": {"merge": "xtp"}}})";
  std::filesystem::create_directories(dir_);
  std::ofstream(file()) << before;
  const std::filesystem::path copy = dir_ / "config.json.bak";
  const auto store = OpenStore();
  EXPECT_FALSE(std::filesystem::exists(copy));  // the file still has them
  ASSERT_TRUE(store->Patch("/server/name", "Desk").ok());
  EXPECT_FALSE(Saved().contains("outputs"));
  const auto text = [&copy] {
    std::ifstream in(copy);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  EXPECT_EQ(text(), before);
  // Later changes leave the copy alone.
  ASSERT_TRUE(store->Patch("/server/name", "Desk 2").ok());
  EXPECT_EQ(text(), before);
}

// A null in the file means "not set", as in a patch: the default stays.
// A key that an earlier version had must not cost the others.
TEST_F(ConfigStoreTest, LeavesOutARetiredKey) {
  std::filesystem::create_directories(dir_);
  std::ofstream(file()) << R"({"inputs": {"sacn": {"from": 3, "nic": "x"}}})";
  const auto store = OpenStore();
  ASSERT_TRUE(store
                  ->Register({.path = "/inputs/sacn",
                              .schema = Json::parse(R"({
                                "type": "object",
                                "additionalProperties": false,
                                "properties":
                                  {"from": {"type": "integer", "minimum": 1,
                                            "maximum": 9}}})"),
                              .defaults = {{"from", 1}},
                              .check = nullptr,
                              .apply = nullptr,
                              .retired = {"nic"}})
                  .ok());
  EXPECT_EQ(store->Get("/inputs/sacn").value(), Json({{"from", 3}}));
}

// The values an operator saved outlive a new name, at any depth.
TEST_F(ConfigStoreTest, ReadsRenamedKeysByTheirOldNames) {
  std::filesystem::create_directories(dir_);
  std::ofstream(file()) << R"({"in": {"old": 3, "each": {"1": {"old": 4},
                                      "2": {"old": 5, "new": 6}}}})";
  auto store = ConfigStore::Open(file(), {{"old", "new"}});
  ASSERT_TRUE(store.ok()) << store.status();
  const Json number = {{"type", "integer"}, {"minimum", 1}, {"maximum", 9}};
  const Json own = {{"type", "object"},
                    {"additionalProperties", false},
                    {"properties", {{"new", number}}}};
  Json schema = own;
  schema["properties"]["each"] = {
      {"type", "object"}, {"maxProperties", 9}, {"additionalProperties", own}};
  ASSERT_TRUE(
      (*store)
          ->Register({.path = "/in",
                      .schema = schema,
                      .defaults = {{"new", 1}, {"each", Json::object()}},
                      .check = nullptr,
                      .apply = nullptr})
          .ok());
  EXPECT_EQ((*store)->Get("/in").value(), Json::parse(R"(
      {"new": 3, "each": {"1": {"new": 4}, "2": {"new": 6}}})"));
  // The next change writes the new names.
  ASSERT_TRUE((*store)->Patch("/in/each/1/new", 7).ok());
  std::ifstream in(file());
  EXPECT_EQ(Json::parse(in), Json::parse(R"(
      {"in": {"new": 3, "each": {"1": {"new": 7}, "2": {"new": 6}}}})"));
}

TEST_F(ConfigStoreTest, AListenerMayReadTheStore) {
  const auto store = OpenStore();
  Json seen;
  store->OnChange([&](const ConfigStore::Change& change) {
    seen = store->Get(change.path).value();
  });
  ASSERT_TRUE(store->Patch("/server/name", "desk").ok());
  EXPECT_EQ(seen["name"], "desk");
}

TEST_F(ConfigStoreTest, ANullInTheFileLeavesTheDefault) {
  std::filesystem::create_directories(dir_);
  std::ofstream(file()) << R"({"outputs": {"artnet": {"merge": null}},
                               "server": null})";
  const auto store = OpenStore();
  EXPECT_EQ(store->Get("/outputs/artnet/merge").value(), "htp");
  EXPECT_EQ(store->Get("/server/name").value(), "host");
  EXPECT_EQ(store->Get("/server/api_port").value(), 4516);
}

TEST_F(ConfigStoreTest, RefusesAFileThatIsNotAJsonObject) {
  std::filesystem::create_directories(dir_);
  std::ofstream(file()) << "[1, 2";
  EXPECT_EQ(ConfigStore::Open(file()).status().code(),
            absl::StatusCode::kDataLoss);
}

TEST_F(ConfigStoreTest, RegisterRejectsOverlapsAndBadFlags) {
  const auto store = OpenStore();
  EXPECT_FALSE(store
                   ->Register({.path = "/outputs/artnet/deep",
                               .schema = Json::object(),
                               .defaults = Json::object(),
                               .check = nullptr,
                               .apply = nullptr})
                   .ok());
  EXPECT_EQ(ErrorCode(store->Register({.path = "/outputs/sacn",
                                       .schema = kArtNetSchema,
                                       .defaults = {{"merge", "htp"}},
                                       .check = nullptr,
                                       .apply = nullptr},
                                      {{"merge", "max"}})),
            "validation_failed");
}

TEST_F(ConfigStoreTest, RegisterRejectsASchemaWithAnUnboundedValue) {
  const absl::Status status = OpenStore()->Register({.path = "/outputs/wsc",
                                                     .schema = Json::parse(R"({
                               "type": "object", "additionalProperties": false,
                               "properties": {"peers": {"type": "array",
                                 "items": {"type": "string", "maxLength": 9}}}
                             })"),
                                                     .defaults = Json::object(),
                                                     .check = nullptr,
                                                     .apply = nullptr});
  EXPECT_EQ(status.code(), absl::StatusCode::kInvalidArgument);
  EXPECT_THAT(status.message(),
              HasSubstr("/outputs/wsc/peers: an array without maxItems"));
}

TEST_F(ConfigStoreTest, NodeChecksRunAfterTheSchema) {
  const auto store = OpenStore();
  ASSERT_TRUE(store
                  ->Register({.path = "/inputs/sacn",
                              .schema = Json::parse(R"({
                                "type": "object", "maxProperties": 2,
                                "additionalProperties":
                                  {"type": "integer", "minimum": 1,
                                   "maximum": 9}})"),
                              .defaults = {{"from", 1}, {"to", 2}},
                              .check =
                                  [](const Json& s) {
                                    std::vector<ValueError> errors;
                                    if (s["from"] == s["to"]) {
                                      errors.push_back(
                                          {.path = "/inputs/sacn/to",
                                           .code = "universe_in_use",
                                           .message = "same universe",
                                           .params = {{"universe", s["to"]}}});
                                    }
                                    return errors;
                                  },
                              .apply = nullptr})
                  .ok());
  const absl::StatusOr<uint64_t> result = store->Patch("/inputs/sacn/to", 1);
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(ErrorDocument(result.status())["error"]["details"][0]["code"],
            "universe_in_use");
}

TEST_F(ConfigStoreTest, ARestartOnlyCollectionIsOneValue) {
  const auto store = OpenStore();
  ASSERT_TRUE(store
                  ->Register({.path = "/usb_dmx/devices",
                              .schema = Json::parse(R"({
                        "type": "object", "x-restart": true,
                        "maxProperties": 4,
                        "additionalProperties": {"enum": [{"universes": [3]}]}
                      })"),
                              .defaults = Json::object(),
                              .check = nullptr,
                              .apply = nullptr})
                  .ok());
  ASSERT_TRUE(
      store->Patch("/usb_dmx/devices", {{"EN1", {{"universes", {3}}}}}).ok());
  EXPECT_EQ(store->PendingRestart(),
            Json::parse(R"([{"path": "/usb_dmx/devices",
                             "saved": {"EN1": {"universes": [3]}},
                             "running": {}, "api": false}])"));
}

TEST_F(ConfigStoreTest, ServesTheSchemaOfAnyPath) {
  const auto store = OpenStore();
  EXPECT_EQ(store->Schema("/outputs/artnet").value(), kArtNetSchema);
  EXPECT_EQ(store->Schema("/server/api_port").value()["x-restart-api"], true);
  const Json root = store->Schema("").value();
  EXPECT_EQ(root["additionalProperties"], false);
  EXPECT_EQ(root["properties"]["outputs"]["properties"]["artnet"],
            kArtNetSchema);
  EXPECT_EQ(ErrorCode(store->Schema("/outputs/kinet").status()), "not_found");
}

}  // namespace
}  // namespace wsc_server::config

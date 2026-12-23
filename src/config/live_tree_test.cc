#include "src/config/live_tree.h"

#include <atomic>
#include <thread>

#include "absl/synchronization/notification.h"
#include "absl/time/clock.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/common/config_error.h"

namespace wsc_server::config {
namespace {

TEST(LiveTreeTest, ReadsOnlyTheNodesOnThePath) {
  LiveTree tree;
  int server_reads = 0;
  ASSERT_TRUE(tree.Register({.path = "/server",
                             .schema = {{"type", "object"}},
                             .get =
                                 [&server_reads] {
                                   ++server_reads;
                                   return Json({{"version", "1.0"}});
                                 }})
                  .ok());
  ASSERT_TRUE(tree.Register({.path = "/artnet/devices",
                             .schema = {{"type", "array"}},
                             .get = [] { return Json::array({"node"}); }})
                  .ok());

  EXPECT_EQ(tree.Get("/artnet").value(), Json({{"devices", {"node"}}}));
  EXPECT_EQ(server_reads, 0);
  EXPECT_EQ(tree.Get("/server/version").value(), "1.0");
  EXPECT_EQ(tree.Get("").value()["artnet"]["devices"][0], "node");
  EXPECT_EQ(ErrorCode(tree.Get("/server/nope").status()), "not_found");
  EXPECT_EQ(ErrorCode(tree.Get("/nope").status()), "not_found");
}

// A state node holding an object; its handler applies merge patches.
struct Patchable {
  Json value = Json::object();
  LiveTree::Node Node(std::string path) {
    return {.path = std::move(path),
            .schema = {{"type", "object"}},
            .get = [this] { return value; },
            .patch =
                [this](const Json& patch) {
                  value.merge_patch(patch);
                  return absl::OkStatus();
                }};
  }
};

TEST(LiveTreeTest, HandsEachNodeItsPartOfAPatch) {
  LiveTree tree;
  Patchable sacn{.value = {{"locks", {{"a", 1}, {"b", 2}}}}};
  Patchable artnet{.value = {{"locks", {{"c", 3}}}}};
  ASSERT_TRUE(tree.Register(sacn.Node("/outputs/sacn")).ok());
  ASSERT_TRUE(tree.Register(artnet.Node("/outputs/artnet")).ok());

  // At the node, below it (rooted at the node), and above two nodes.
  ASSERT_TRUE(tree.Patch("/outputs/sacn", {{"locks", {{"a", nullptr}}}}).ok());
  ASSERT_TRUE(tree.Patch("/outputs/sacn/locks/b", nullptr).ok());
  EXPECT_EQ(sacn.value, Json({{"locks", Json::object()}}));
  ASSERT_TRUE(
      tree.Patch("", {{"outputs", {{"artnet", {{"locks", {{"c", nullptr}}}}}}}})
          .ok());
  EXPECT_EQ(artnet.value, Json({{"locks", Json::object()}}));
}

TEST(LiveTreeTest, RefusesPatchesNoNodeTakes) {
  LiveTree tree;
  Patchable sacn;
  ASSERT_TRUE(tree.Register(sacn.Node("/outputs/sacn")).ok());
  ASSERT_TRUE(tree.Register({.path = "/server",
                             .schema = {{"type", "object"}},
                             .get = [] { return Json::object(); }})
                  .ok());

  EXPECT_EQ(ErrorCode(tree.Patch("/nope", {{"a", 1}})), "not_found");
  EXPECT_EQ(ErrorCode(tree.Patch("/server", {{"a", 1}})), "read_only");
  EXPECT_EQ(ErrorCode(tree.Patch("", {{"outputs", {{"midi", 1}}}})),
            "validation_failed");
  EXPECT_EQ(ErrorCode(tree.Patch("/outputs", 1)), "validation_failed");
  EXPECT_EQ(sacn.value, Json::object());
}

// One node's part is wrong: the other's is not applied either.
TEST(LiveTreeTest, ChecksEveryPartBeforeItAppliesOne) {
  LiveTree tree;
  Patchable sacn;
  Patchable artnet;
  LiveTree::Node strict = artnet.Node("/outputs/artnet");
  strict.check = [](const Json& patch) {
    return patch.is_object() ? absl::OkStatus()
                             : Error(kValidationFailed, "no object");
  };
  ASSERT_TRUE(tree.Register(sacn.Node("/outputs/sacn")).ok());
  ASSERT_TRUE(tree.Register(std::move(strict)).ok());
  EXPECT_EQ(
      ErrorCode(tree.Patch("/outputs", {{"sacn", {{"a", 1}}}, {"artnet", 5}})),
      "validation_failed");
  EXPECT_EQ(sacn.value, Json::object());
}

TEST(LiveTreeTest, NodesLeaveWithTheirGroup) {
  LiveTree tree;
  Patchable sacn;
  {
    LiveNodes nodes(tree);
    ASSERT_TRUE(nodes.Register(sacn.Node("/outputs/sacn")).ok());
    EXPECT_TRUE(tree.Get("/outputs/sacn").ok());
    EXPECT_FALSE(nodes.Register(sacn.Node("/outputs/sacn")).ok());
  }
  EXPECT_FALSE(tree.Get("/outputs/sacn").ok());
}

TEST(LiveTreeTest, ComposesTheSchema) {
  LiveTree tree;
  ASSERT_TRUE(tree.Register({.path = "/artnet/devices",
                             .schema = {{"type", "array"}},
                             .get = [] { return Json::array(); }})
                  .ok());
  EXPECT_EQ(tree.Schema("/artnet/devices").value(), Json({{"type", "array"}}));
  EXPECT_EQ(tree.Schema("").value()["properties"]["artnet"]["type"], "object");
  EXPECT_EQ(ErrorCode(tree.Schema("/other").status()), "not_found");
}

TEST(LiveTreeTest, UnregisterWaitsForAReadInProgress) {
  LiveTree tree;
  absl::Notification reading;
  absl::Notification release;
  std::atomic<bool> owner_alive = true;
  ASSERT_TRUE(tree.Register({.path = "/a",
                             .schema = {},
                             .get =
                                 [&] {
                                   reading.Notify();
                                   release.WaitForNotification();
                                   return Json(owner_alive.load());
                                 }})
                  .ok());
  std::thread reader([&] { EXPECT_EQ(tree.Get("/a").value(), true); });
  reading.WaitForNotification();
  std::thread remover([&] {
    tree.Unregister("/a");
    owner_alive = false;  // the owner may go now
  });
  absl::SleepFor(absl::Milliseconds(50));
  EXPECT_TRUE(owner_alive);  // Unregister still waits for the getter
  release.Notify();
  reader.join();
  remover.join();
  EXPECT_EQ(ErrorCode(tree.Get("/a").status()), "not_found");
}

TEST(LiveTreeTest, RejectsOverlappingNodes) {
  LiveTree tree;
  ASSERT_TRUE(tree.Register({.path = "/a", .schema = {}, .get = nullptr}).ok());
  EXPECT_FALSE(
      tree.Register({.path = "/a/b", .schema = {}, .get = nullptr}).ok());
}

}  // namespace
}  // namespace wsc_server::config

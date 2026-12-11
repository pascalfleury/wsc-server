#include "src/config/live_tree.h"

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/config/config_error.h"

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

TEST(LiveTreeTest, RejectsOverlappingNodes) {
  LiveTree tree;
  ASSERT_TRUE(tree.Register({.path = "/a", .schema = {}, .get = nullptr}).ok());
  EXPECT_FALSE(
      tree.Register({.path = "/a/b", .schema = {}, .get = nullptr}).ok());
}

}  // namespace
}  // namespace wsc_server::config

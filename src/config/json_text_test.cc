#include "src/config/json_text.h"

#include <string>

#include "absl/status/statusor.h"
#include "gtest/gtest.h"
#include "src/config/config_error.h"

namespace wsc_server::config {
namespace {

TEST(JsonTextTest, ParsesUpToTheDepthLimit) {
  EXPECT_EQ(ParseJson("[[1]]", 2).value(), Json::parse("[[1]]"));
  const absl::StatusOr<Json> deep = ParseJson("[[[1]]]", 2);
  ASSERT_FALSE(deep.ok());
  EXPECT_EQ(ErrorCode(deep.status()), kBadJson);
}

TEST(JsonTextTest, RejectsTextThatIsNotJson) {
  const absl::StatusOr<Json> bad = ParseJson("{");
  ASSERT_FALSE(bad.ok());
  EXPECT_EQ(ErrorCode(bad.status()), kBadJson);
}

TEST(JsonTextTest, DumpsBytesThatAreNotUtf8AsReplacements) {
  EXPECT_EQ(DumpJson(Json(std::string("a\xFF"))), "\"a\xEF\xBF\xBD\"");
}

}  // namespace
}  // namespace wsc_server::config

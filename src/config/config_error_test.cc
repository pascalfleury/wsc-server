#include "src/config/config_error.h"

#include "absl/status/status.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server::config {
namespace {

TEST(ConfigErrorTest, DocumentCarriesCodeParamsAndDetails) {
  const absl::Status status = ValidationFailed(
      {{.path = "/outputs/artnet/merge",
        .code = "enum",
        .message = "\"xtp\" is not one of htp, ltp",
        .params = {{"value", "xtp"}, {"allowed", {"htp", "ltp"}}}}});
  EXPECT_EQ(status.code(), absl::StatusCode::kInvalidArgument);
  EXPECT_EQ(ErrorCode(status), "validation_failed");
  EXPECT_EQ(ErrorDocument(status), Json::parse(R"({"error": {
              "code": "validation_failed",
              "message": "1 value was rejected",
              "params": {"count": 1},
              "details": [{"path": "/outputs/artnet/merge", "code": "enum",
                           "message": "\"xtp\" is not one of htp, ltp",
                           "params": {"value": "xtp",
                                      "allowed": ["htp", "ltp"]}}]}})"));
}

TEST(ConfigErrorTest, StatusCodeFollowsTheErrorCode) {
  EXPECT_EQ(Error(kNotFound, "x").code(), absl::StatusCode::kNotFound);
  EXPECT_EQ(Error(kReadOnly, "x").code(), absl::StatusCode::kPermissionDenied);
  EXPECT_EQ(Error(kStaleRevision, "x").code(),
            absl::StatusCode::kFailedPrecondition);
  EXPECT_EQ(Error(kBadJson, "x").code(), absl::StatusCode::kInvalidArgument);
}

TEST(ConfigErrorTest, OtherStatusesBecomeInternal) {
  const absl::Status status = absl::UnavailableError("disk gone");
  EXPECT_EQ(ErrorCode(status), "internal");
  EXPECT_EQ(ErrorDocument(status)["error"]["message"], "disk gone");
}

}  // namespace
}  // namespace wsc_server::config

#include "src/web_app/web_app.h"

#include <algorithm>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/api/web_file.h"

namespace wsc_server {
namespace {

TEST(WebAppTest, HasAStartPageAndCompressedFiles) {
  const auto files = WebAppFiles();
  if (files.empty()) GTEST_SKIP() << "built without the web app";
  const auto start = std::ranges::find(files, "/", &WebFile::path);
  ASSERT_NE(start, files.end());
  EXPECT_EQ(start->type, "text/html; charset=utf-8");
  for (const WebFile& file : files) {
    EXPECT_THAT(file.gzip, testing::StartsWith("\x1f\x8b")) << file.path;
    EXPECT_THAT(file.etag,
                testing::AllOf(testing::SizeIs(18), testing::StartsWith("\""),
                               testing::EndsWith("\"")))
        << file.path;
  }
}

}  // namespace
}  // namespace wsc_server

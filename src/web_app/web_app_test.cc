#include "src/web_app/web_app.h"

#include <algorithm>
#include <string>

#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/api/web_file.h"

namespace wsc_server {
namespace {

TEST(WebAppTest, HasAStartPageAndTheFilesItLoads) {
  const auto files = WebAppFiles();
  const auto start = std::ranges::find(files, "/", &WebFile::path);
  ASSERT_NE(start, files.end());
  EXPECT_EQ(start->type, "text/html; charset=utf-8");
  EXPECT_TRUE(start->content.starts_with("<!DOCTYPE html>"));
  EXPECT_TRUE(start->content.ends_with("</html>\n"));
  for (const WebFile& file : files) {
    EXPECT_FALSE(file.content.empty()) << file.path;
  }
  for (const char* name : {"app.mjs", "style.css"}) {
    EXPECT_THAT(start->content, testing::HasSubstr(name));
    EXPECT_NE(std::ranges::find(files, std::string("/") + name, &WebFile::path),
              files.end())
        << name;
  }
}

}  // namespace
}  // namespace wsc_server

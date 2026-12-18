#include "src/core/atomic_file.h"

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

#include "gtest/gtest.h"

namespace wsc_server {
namespace {

std::string Read(const std::filesystem::path& file) {
  std::ifstream in(file, std::ios::binary);
  std::stringstream text;
  text << in.rdbuf();
  return text.str();
}

class AtomicFileTest : public testing::Test {
 protected:
  void SetUp() override {
    const auto* info = testing::UnitTest::GetInstance()->current_test_info();
    dir_ = std::filesystem::path(testing::TempDir()) /
           (std::string("wsc_atomic_") + info->name());
    std::filesystem::remove_all(dir_, ignored_);
    std::filesystem::create_directories(dir_);
  }
  void TearDown() override { std::filesystem::remove_all(dir_, ignored_); }

  std::filesystem::path dir_;
  std::error_code ignored_;
};

TEST_F(AtomicFileTest, ReplacesTheFile) {
  const std::filesystem::path file = dir_ / "config.json";
  ASSERT_TRUE(WriteFileAtomically(file, "old").ok());
  ASSERT_TRUE(WriteFileAtomically(file, "new").ok());
  EXPECT_EQ(Read(file), "new");
  EXPECT_FALSE(std::filesystem::exists(dir_ / "config.json.tmp"));
}

// A temporary file left there, or put there by someone else, is not
// written through: a link to another file leaves that file alone.
TEST_F(AtomicFileTest, NeverWritesThroughALeftTemporaryFile) {
  const std::filesystem::path file = dir_ / "config.json";
  const std::filesystem::path other = dir_ / "other";
  std::ofstream(other) << "keep";
  std::error_code ec;
  std::filesystem::create_symlink(other, dir_ / "config.json.tmp", ec);
  if (ec) GTEST_SKIP() << "no symbolic links here: " << ec.message();
  ASSERT_TRUE(WriteFileAtomically(file, "new").ok());
  EXPECT_EQ(Read(other), "keep");
  EXPECT_EQ(Read(file), "new");
  EXPECT_FALSE(std::filesystem::is_symlink(file));
}

}  // namespace
}  // namespace wsc_server

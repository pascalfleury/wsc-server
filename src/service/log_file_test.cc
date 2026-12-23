#include "src/service/log_file.h"

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

#include "absl/log/log.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server {
namespace {

using ::testing::AllOf;
using ::testing::HasSubstr;
using ::testing::Not;

class LogFileTest : public testing::Test {
 protected:
  void SetUp() override { std::filesystem::remove_all(dir_, ignored_); }
  void TearDown() override { std::filesystem::remove_all(dir_, ignored_); }

  static std::string Read(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }

  const std::filesystem::path dir_ =
      std::filesystem::path(testing::TempDir()) /
      (std::string("wsc_log_file_") +
       testing::UnitTest::GetInstance()->current_test_info()->name());
  const std::filesystem::path file_ = dir_ / "logs" / "server.log";
  const std::filesystem::path old_ = dir_ / "logs" / "server.log.1";
  std::error_code ignored_;
};

TEST_F(LogFileTest, GoesOnWithTheFileOfTheRunBefore) {
  for (const char* line : {"first run", "second run"}) {
    const LogFile log(file_);
    LOG(INFO) << line;
  }
  LOG(INFO) << "after it";
  EXPECT_THAT(Read(file_),
              AllOf(HasSubstr("first run\n"), HasSubstr("second run\n"),
                    Not(HasSubstr("after it"))));
}

TEST_F(LogFileTest, KeepsOneOldFileAndTheLimit) {
  const LogFile log(file_, 1000);
  for (int i = 0; i < 100; ++i) LOG(INFO) << "line " << i;
  EXPECT_LE(std::filesystem::file_size(file_), 1000u);
  EXPECT_LE(std::filesystem::file_size(old_), 1000u);
  EXPECT_THAT(Read(old_) + Read(file_),
              AllOf(HasSubstr("line 99\n"), HasSubstr("line 90\n"),
                    Not(HasSubstr("line 1\n"))));
}

TEST_F(LogFileTest, LogsOnWithoutAFile) {
  std::ofstream(dir_) << "a file where the folder should be";
  const LogFile log(file_);
  LOG(INFO) << "still running";
  EXPECT_FALSE(std::filesystem::exists(file_));
}

}  // namespace
}  // namespace wsc_server

#include "src/app/lock_file.h"

#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>

#include "absl/status/status.h"
#include "absl/time/clock.h"
#include "absl/time/time.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/shaping/range_locks.h"
#include "src/shaping/universe_merge.h"

namespace wsc_server {
namespace {

using ::testing::ElementsAre;
using ::testing::IsEmpty;

const RangeLock kMotor = {
    .stream = {.output = "sacn", .where = "10.0.0.7:5568", .universe = 7},
    .range = {.first = 1,
              .last = 2,
              .on_loss = RangeLoss::kHold,
              .values = {10, 20}}};
const RangeLock kFog = {
    .stream = {.output = "dmx512", .where = "all", .universe = 0},
    .range = {.first = 512,
              .last = 512,
              .on_loss = RangeLoss::kSafeValue,
              .values = {0}}};

class LockFileTest : public testing::Test {
 protected:
  void SetUp() override {
    const auto* info = testing::UnitTest::GetInstance()->current_test_info();
    dir_ = std::filesystem::path(testing::TempDir()) /
           (std::string("wsc_locks_") + info->name());
    std::filesystem::remove_all(dir_, ignored_);
  }
  void TearDown() override { std::filesystem::remove_all(dir_, ignored_); }

  std::filesystem::path dir_;
  std::error_code ignored_;
};

TEST_F(LockFileTest, KeepsLocksUntilTheyAreReleased) {
  const std::filesystem::path file = dir_ / "locks.json";
  {
    const auto locks = LockFile::Open(file);
    ASSERT_TRUE(locks.ok()) << locks.status();
    EXPECT_THAT((*locks)->locks().All(), IsEmpty());
    (*locks)->locks().Add(kMotor.stream, {kMotor.range});
    (*locks)->locks().Add(kFog.stream, {kFog.range});
  }
  {
    const auto locks = LockFile::Open(file);
    ASSERT_TRUE(locks.ok()) << locks.status();
    EXPECT_THAT((*locks)->locks().All(), ElementsAre(kFog, kMotor));
    (*locks)->locks().Release(kFog.stream, 512, 512);
  }
  const auto locks = LockFile::Open(file);
  ASSERT_TRUE(locks.ok()) << locks.status();
  EXPECT_THAT((*locks)->locks().All(), ElementsAre(kMotor));
}

// A crash comes without a warning: a lock is on the disk right away, and as
// soon as the disk takes it when it failed.
TEST_F(LockFileTest, WritesAtOnceAndTriesAgain) {
  { std::ofstream(dir_) << "in the way of the directory"; }
  const std::filesystem::path file = dir_ / "locks.json";
  const auto locks = LockFile::Open(file, absl::Milliseconds(20));
  ASSERT_TRUE(locks.ok()) << locks.status();
  (*locks)->locks().Add(kMotor.stream, {kMotor.range});
  absl::SleepFor(absl::Milliseconds(100));
  ASSERT_TRUE(std::filesystem::remove(dir_));
  for (int i = 0; i < 500 && !std::filesystem::exists(file); ++i) {
    absl::SleepFor(absl::Milliseconds(10));
  }
  const auto after_a_crash = LockFile::Open(file);
  ASSERT_TRUE(after_a_crash.ok()) << after_a_crash.status();
  EXPECT_THAT((*after_a_crash)->locks().All(), ElementsAre(kMotor));
}

TEST_F(LockFileTest, RefusesAFileItCannotRead) {
  std::filesystem::create_directories(dir_);
  const std::filesystem::path file = dir_ / "locks.json";
  for (const std::string_view text :
       {"", "{}", "[1]", R"([{"output": "sacn"}])",
        R"([{"output": "sacn", "where": "all", "universe": 7, "first": 0,
             "last": 1, "on_loss": "hold", "values": [1, 2]}])",
        R"([{"output": "sacn", "where": "all", "universe": 7, "first": 1,
             "last": 2, "on_loss": "hold", "values": [1]}])"}) {
    {
      std::ofstream(file) << text;
    }
    EXPECT_EQ(LockFile::Open(file).status().code(), absl::StatusCode::kDataLoss)
        << text;
  }
}

}  // namespace
}  // namespace wsc_server

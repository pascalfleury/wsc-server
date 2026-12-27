#include "src/outputs/timecode.h"

#include <cstdint>

#include "gtest/gtest.h"
#include "src/midi/midi.h"

namespace wsc_server {
namespace {

TEST(TimecodeTest, HasTheRatesOfMtc) {
  const auto mtc = [](uint8_t h, uint8_t m, uint8_t s, uint8_t f, uint8_t r) {
    return ToMtc(
        {.hours = h, .minutes = m, .seconds = s, .frames = f, .rate = r});
  };
  EXPECT_EQ(mtc(1, 2, 3, 24, 25).value().rate, midi::MtcRate::k25);
  EXPECT_EQ(mtc(1, 2, 3, 59, 60).value(), mtc(1, 2, 3, 29, 30).value());
  EXPECT_FALSE(mtc(1, 2, 3, 25, 25).ok());
  EXPECT_FALSE(mtc(24, 0, 0, 0, 25).ok());
  EXPECT_FALSE(mtc(0, 60, 0, 0, 25).ok());
  EXPECT_FALSE(mtc(0, 0, 60, 0, 25).ok());
  EXPECT_FALSE(mtc(0, 0, 0, 0, 50).ok());
}

}  // namespace
}  // namespace wsc_server

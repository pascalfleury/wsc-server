#include "src/usb_dmx/codec/open_dmx.h"

#include <array>
#include <cstdint>
#include <span>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server::usb_dmx::open_dmx {
namespace {

using ::testing::ElementsAre;

TEST(OpenDmxTest, FrameIsTheStartCodeThenTheSlots) {
  std::array<uint8_t, kMaxFrameSize> out{};
  constexpr std::array<uint8_t, 3> kSlots = {255, 128, 7};
  const size_t size = EncodeFrame(kSlots, out).value();
  EXPECT_THAT(std::span(out).first(size), ElementsAre(0, 255, 128, 7));
  EXPECT_FALSE(EncodeFrame(std::vector<uint8_t>(513), out).ok());
}

TEST(OpenDmxTest, AFullFrameTakes22MillisecondsOnTheWire) {
  EXPECT_EQ(WireTime(513), absl::Microseconds(22572));
  EXPECT_GE(kBreak, absl::Microseconds(92));
  EXPECT_GE(kMarkAfterBreak, absl::Microseconds(12));
}

}  // namespace
}  // namespace wsc_server::usb_dmx::open_dmx

#include "src/usb_dmx/widget.h"

#include <cstdint>

#include "gtest/gtest.h"

namespace wsc_server::usb_dmx {
namespace {

TEST(WidgetTest, EveryKindHasItsOwnRowAndRoundTripsItsApiName) {
  for (uint8_t i = 0; i <= static_cast<uint8_t>(WidgetKind::kPeperoni); ++i) {
    const auto kind = static_cast<WidgetKind>(i);
    const WidgetTraits& traits = TraitsOf(kind);
    EXPECT_EQ(traits.kind, kind);
    EXPECT_EQ(ParseWidgetKind(traits.api_name), kind) << traits.api_name;
  }
}

TEST(WidgetTest, OpenDmxIsTimedByTheServerAt30Hz) {
  const WidgetTraits& open = TraitsOf(WidgetKind::kOpenDmx);
  EXPECT_EQ(open.timing, Timing::kServer);
  EXPECT_EQ(open.min_frame_interval, absl::Seconds(1) / 30);
  EXPECT_EQ(TraitsOf(WidgetKind::kEnttecProMk2).default_outputs, 2);
}

TEST(WidgetTest, UnknownApiName) {
  EXPECT_FALSE(ParseWidgetKind("auto").has_value());
}

}  // namespace
}  // namespace wsc_server::usb_dmx

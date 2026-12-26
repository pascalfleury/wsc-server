#include "src/app/universe_settings.h"

#include <vector>

#include "absl/time/time.h"
#include "gtest/gtest.h"
#include "src/config/param.h"
#include "src/shaping/universe_stream.h"

namespace wsc_server {
namespace {

// What a stream got when it began follows every later change.
TEST(UniverseSettingsTest, AStreamFollowsItsUniverseThenItsOutput) {
  std::vector<config::LiveParam*> all;
  config::RateParam max(all, {.path = "/o/max_rate_hz",
                              .initial = 40,
                              .min = 1,
                              .max = 44,
                              .description = ""});
  config::RateParam min(all, {.path = "/o/min_rate_hz",
                              .initial = 1,
                              .min = 1,
                              .max = 44,
                              .description = ""});
  config::FlagParam partial(
      all, {.path = "/o/partial_dmx", .initial = false, .description = ""});
  UniverseSettings universes(all, "/o/universes", max, min, partial);
  const UniversePolicy three = universes.Of(3);
  const UniversePolicy four = universes.Of(4);
  EXPECT_EQ(three.rates.min_send_interval.Get(), absl::Milliseconds(25));

  universes.Set({{"3", {{"max_rate_hz", 20}}}, {"5", {{"min_rate_hz", 2}}}});
  EXPECT_EQ(three.rates.min_send_interval.Get(), absl::Milliseconds(50));
  EXPECT_EQ(three.rates.keepalive_interval.Get(), absl::Seconds(1));
  EXPECT_EQ(four.rates.min_send_interval.Get(), absl::Milliseconds(25));
  EXPECT_EQ(universes.Of(5).rates.keepalive_interval.Get(),
            absl::Milliseconds(500));

  max.Set(10);
  min.Set(4);
  EXPECT_EQ(three.rates.min_send_interval.Get(),
            absl::Milliseconds(50));  // its own
  EXPECT_EQ(three.rates.keepalive_interval.Get(), absl::Milliseconds(250));
  EXPECT_EQ(four.rates.min_send_interval.Get(), absl::Milliseconds(100));

  universes.Set(config::Json::object());
  EXPECT_EQ(three.rates.min_send_interval.Get(), absl::Milliseconds(100));

  universes.Set({{"3", {{"partial_dmx", true}}}});
  EXPECT_TRUE(three.partial_dmx.Get());
  EXPECT_FALSE(four.partial_dmx.Get());
  partial.Set(true);
  universes.Set({{"3", {{"partial_dmx", false}}}});
  EXPECT_FALSE(three.partial_dmx.Get());
  EXPECT_TRUE(four.partial_dmx.Get());
  universes.Set(config::Json::object());
  EXPECT_TRUE(three.partial_dmx.Get());
}

}  // namespace
}  // namespace wsc_server

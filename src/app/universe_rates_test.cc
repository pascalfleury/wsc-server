#include "src/app/universe_rates.h"

#include <vector>

#include "absl/time/time.h"
#include "gtest/gtest.h"
#include "src/config/param.h"
#include "src/shaping/policy.h"

namespace wsc_server {
namespace {

// What a stream got when it began follows every later change.
TEST(UniverseRatesTest, AStreamFollowsItsUniverseThenItsOutput) {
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
  UniverseRates rates(all, "/o/rates", max, min);
  const RateLimits three = rates.Of(3);
  const RateLimits four = rates.Of(4);
  EXPECT_EQ(three.min_send_interval.Get(), absl::Milliseconds(25));

  rates.Set({{"3", {{"max_rate_hz", 20}}}, {"5", {{"min_rate_hz", 2}}}});
  EXPECT_EQ(three.min_send_interval.Get(), absl::Milliseconds(50));
  EXPECT_EQ(three.keepalive_interval.Get(), absl::Seconds(1));
  EXPECT_EQ(four.min_send_interval.Get(), absl::Milliseconds(25));
  EXPECT_EQ(rates.Of(5).keepalive_interval.Get(), absl::Milliseconds(500));

  max.Set(10);
  min.Set(4);
  EXPECT_EQ(three.min_send_interval.Get(), absl::Milliseconds(50));  // its own
  EXPECT_EQ(three.keepalive_interval.Get(), absl::Milliseconds(250));
  EXPECT_EQ(four.min_send_interval.Get(), absl::Milliseconds(100));

  rates.Set(config::Json::object());
  EXPECT_EQ(three.min_send_interval.Get(), absl::Milliseconds(100));
}

}  // namespace
}  // namespace wsc_server

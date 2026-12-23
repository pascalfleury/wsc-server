#include "src/translators/osc/osc_to_wsc.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "gtest/gtest.h"
#include "libwsc/types.h"
#include "src/common/address_pattern.h"
#include "src/common/config_error.h"
#include "src/feedback/feedback.h"
#include "src/osc/osc.h"
#include "src/outputs/datagram_sender.h"
#include "src/outputs/osc/osc_map.h"
#include "src/platform/ip_address.h"

namespace wsc_server {
namespace {

using config::Json;

constexpr Ipv4Address kDevice = {10, 0, 0, 5};

OscMapping Mapping(std::string_view address, bool cue, std::string path) {
  return {.address = AddressPattern::Parse(address).value(),
          .destination = std::nullopt,
          .cue = cue,
          .action = std::nullopt,
          .path = std::move(path),
          .type = std::nullopt,
          .on_loss = std::nullopt};
}

Feedback Translate(std::string_view path, std::vector<osc::Value> arguments,
                   const std::vector<OscMapping>& map = {}) {
  return OscToWsc(kDevice, {.address = path, .arguments = std::move(arguments)},
                  map);
}

TEST(OscToWscTest, ReadsTheTargetMapBackwards) {
  std::vector<OscMapping> map = {
      Mapping("audio.channel.INDEX.level", false, "/ch/{index}/mix/fader"),
      Mapping("lighting.cue.INDEX", true, "/cue/{index}/{action}"),
      Mapping("lighting.cue.INDEX", true, "/eos/out/fire/{index}")};
  map[2].action = wsc::CueAction::kStart;
  const Feedback level = Translate("/ch/03/mix/fader", {0.75}, map);
  EXPECT_EQ(level.message, Json({{"source", "osc"},
                                 {"from", "10.0.0.5"},
                                 {"address", "audio.channel.3.level"},
                                 {"value", 0.75}}));
  EXPECT_FALSE(level.event);
  const Feedback cue = Translate("/cue/42/release", {}, map);
  EXPECT_EQ(cue.address, "lighting.cue.42");
  EXPECT_EQ(cue.message["action"], "release");
  EXPECT_TRUE(cue.event);
  const Feedback fired = Translate("/eos/out/fire/7", {int64_t{1}}, map);
  EXPECT_EQ(fired.message["action"], "start");
  EXPECT_TRUE(fired.event);

  map[0].destination = Ipv4Endpoint{.address = {10, 0, 0, 6}, .port = 8000};
  EXPECT_EQ(Translate("/ch/3/mix/fader", {0.75}, map).address, "");
  // Whatever port it answers from.
  map[0].destination = Ipv4Endpoint{.address = kDevice, .port = 8000};
  EXPECT_NE(Translate("/ch/3/mix/fader", {0.75}, map).address, "");
}

TEST(OscToWscTest, ReadsAWscAddressWithoutAnEntry) {
  EXPECT_EQ(Translate("/lighting/layer/2/intensity", {0.5}).address,
            "lighting.layer.2.intensity");
  const Feedback cue = Translate("/lighting/cue/42/START", {});
  EXPECT_EQ(cue.address, "lighting.cue.42");
  EXPECT_EQ(cue.message["action"], "start");
}

TEST(OscToWscTest, GivesTheMessageItselfOtherwise) {
  const Feedback feedback = Translate(
      "/meters/1", {std::monostate{}, int64_t{3}, true, std::string_view("x")});
  EXPECT_EQ(feedback.message, Json({{"source", "osc"},
                                    {"from", "10.0.0.5"},
                                    {"path", "/meters/1"},
                                    {"value", {nullptr, 3, true, "x"}}}));
  EXPECT_FALSE(feedback.event);
  for (const std::string_view path : {"/", "/lighting", "/lighting//x"}) {
    const Feedback raw = Translate(path, {});
    EXPECT_EQ(raw.message["path"], std::string(path));
    EXPECT_FALSE(raw.message.contains("value"));
    EXPECT_TRUE(raw.event);
  }
}

}  // namespace
}  // namespace wsc_server

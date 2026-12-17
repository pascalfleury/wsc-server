#include "src/translators/midi/midi_to_wsc.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "gtest/gtest.h"
#include "libwsc/types.h"
#include "src/config/config_error.h"
#include "src/feedback/feedback.h"
#include "src/midi/midi.h"
#include "src/outputs/address_pattern.h"
#include "src/outputs/midi/midi_map.h"

namespace wsc_server {
namespace {

using config::Json;
using midi::Kind;

MidiMapping Mapping(std::string_view address, bool cue,
                    std::variant<ChannelTarget, MscTarget> target,
                    std::optional<wsc::CueAction> action = std::nullopt) {
  return {.address = AddressPattern::Parse(address).value(),
          .port = std::nullopt,
          .cue = cue,
          .action = action,
          .target = std::move(target),
          .on_loss = std::nullopt};
}

midi::Event Channel(Kind kind, uint8_t channel, uint8_t number, uint8_t value) {
  return midi::ChannelEvent{
      .kind = kind, .channel = channel, .number = number, .value = value};
}

midi::Event Go(std::string cue, std::string list = "",
               midi::MscFormat format = midi::MscFormat::kLighting) {
  return midi::ShowControlEvent{.device_id = 1,
                                .format = format,
                                .command = midi::MscCommand::kGo,
                                .cue = std::move(cue),
                                .list = std::move(list)};
}

TEST(MidiToWscTest, ReadsTheTargetMapBackwards) {
  const std::vector<MidiMapping> map = {
      Mapping("audio.channel.INDEX.level", false,
              ChannelTarget{.kind = Kind::kControlChange,
                            .channel = std::nullopt,
                            .number = 7}),
      Mapping("lighting.cue.INDEX", true,
              ChannelTarget{.kind = Kind::kNote,
                            .channel = 1,
                            .number = std::nullopt,
                            .value = 100},
              wsc::CueAction::kStart),
      Mapping("lighting.cue.INDEX", true,
              ChannelTarget{.kind = Kind::kNote,
                            .channel = 1,
                            .number = std::nullopt,
                            .value = 0},
              wsc::CueAction::kStop),
      Mapping("audio.scene.INDEX.value", false,  // its index is not sent
              ChannelTarget{
                  .kind = Kind::kProgramChange, .channel = 2, .number = 0}),
      Mapping("audio.scene.1.value", false,
              ChannelTarget{
                  .kind = Kind::kProgramChange, .channel = 2, .number = 0})};
  const Feedback level =
      MidiToWsc(2, Channel(Kind::kControlChange, 3, 7, 64), map);
  EXPECT_EQ(level.message, Json({{"source", "midi"},
                                 {"port", 2},
                                 {"address", "audio.channel.3.level"},
                                 {"value", 0.5039}}));
  EXPECT_EQ(level.address, "audio.channel.3.level");
  EXPECT_FALSE(level.event);

  const Feedback start = MidiToWsc(0, Channel(Kind::kNote, 1, 42, 12), map);
  EXPECT_EQ(start.message, Json({{"source", "midi"},
                                 {"port", 0},
                                 {"address", "lighting.cue.42"},
                                 {"action", "start"}}));
  EXPECT_TRUE(start.event);
  EXPECT_EQ(MidiToWsc(0, Channel(Kind::kNote, 1, 42, 0), map).message["action"],
            "stop");
  const Feedback scene =
      MidiToWsc(0, Channel(Kind::kProgramChange, 2, 5, 0), map);
  EXPECT_EQ(scene.address, "audio.scene.1.value");
  EXPECT_EQ(scene.message["value"], 5);
}

TEST(MidiToWscTest, GivesTheMessageItselfWithoutAnEntry) {
  std::vector<MidiMapping> map = {Mapping(
      "audio.channel.INDEX.level", false,
      ChannelTarget{
          .kind = Kind::kControlChange, .channel = std::nullopt, .number = 7})};
  map[0].port = 5;  // another port
  const Feedback control =
      MidiToWsc(0, Channel(Kind::kControlChange, 3, 7, 64), map);
  EXPECT_EQ(control.message, Json({{"source", "midi"},
                                   {"port", 0},
                                   {"message", "control_change"},
                                   {"channel", 3},
                                   {"number", 7},
                                   {"value", 64}}));
  EXPECT_EQ(control.address, "");
  EXPECT_FALSE(control.event);
  const Feedback note = MidiToWsc(0, Channel(Kind::kNote, 3, 7, 0), {});
  EXPECT_EQ(note.message["message"], "note");
  EXPECT_TRUE(note.event);
  const Feedback program =
      MidiToWsc(0, Channel(Kind::kProgramChange, 3, 7, 0), {});
  EXPECT_FALSE(program.message.contains("value"));
  EXPECT_TRUE(program.event);
}

TEST(MidiToWscTest, TurnsMscIntoCues) {
  const std::vector<MidiMapping> map = {
      Mapping("lighting.group.INDEX.cue.INDEX", true,
              MscTarget{.device_id = midi::kMscAllCall,
                        .format = midi::MscFormat::kLighting,
                        .list = "{index}",
                        .cue = "{index}.5"})};
  const Feedback mapped = MidiToWsc(0, Go("42.5", "3"), map);
  EXPECT_EQ(mapped.message, Json({{"source", "midi"},
                                  {"port", 0},
                                  {"address", "lighting.group.3.cue.42"},
                                  {"action", "start"},
                                  {"list", "3"}}));
  EXPECT_TRUE(mapped.event);
  // Without an entry, as the output sends it.
  EXPECT_EQ(MidiToWsc(0, Go("42"), map).address, "lighting.cue.42");
  EXPECT_EQ(MidiToWsc(0, Go("7", "", midi::MscFormat::kSound), map).address,
            "audio.cue.7");
  // A point cue, or no cue, has no such address.
  const Feedback raw = MidiToWsc(0, Go("42.5"), {});
  EXPECT_EQ(raw.message, Json({{"source", "midi"},
                               {"port", 0},
                               {"message", "msc"},
                               {"device_id", 1},
                               {"format", 1},
                               {"command", "go"},
                               {"cue", "42.5"}}));
  EXPECT_FALSE(MidiToWsc(0, Go(""), {}).message.contains("cue"));
}

}  // namespace
}  // namespace wsc_server

#ifndef WSC_SERVER_SRC_MIDI_MIDI_H_
#define WSC_SERVER_SRC_MIDI_MIDI_H_

#include <array>
#include <compare>
#include <cstdint>
#include <string_view>
#include <vector>

#include "absl/status/status.h"

// Encodes the MIDI 1.0 messages that the MIDI output sends: channel
// messages, MIDI Show Control (MSC) and MIDI Time Code (MTC).
namespace wsc_server::midi {

using Bytes = std::vector<uint8_t>;

// The status byte's upper four bits.
enum class Kind : uint8_t {
  kNote = 0x90,  // note on; velocity 0 is note off
  kControlChange = 0xB0,
  kProgramChange = 0xC0,
};

// `channel` is 1-16 as users count it, the others 0-127. A program change
// has only the program, its `number`.
Bytes ChannelMessage(Kind kind, uint8_t channel, uint8_t number, uint8_t value);

// The device ID that every MSC device listens to.
inline constexpr uint8_t kMscAllCall = 0x7F;

// The "general" command format of each MSC device family.
enum class MscFormat : uint8_t {
  kLighting = 0x01,
  kSound = 0x10,
  kMachinery = 0x20,
  kVideo = 0x30,
  kProjection = 0x40,
  kProcessControl = 0x50,
  kPyro = 0x60,
  kAll = 0x7F,
};

enum class MscCommand : uint8_t {
  kGo = 0x01,
  kStop = 0x02,
  kResume = 0x03,
  kLoad = 0x05,
  kGoOff = 0x0B,
};

// Whether `text` can be an MSC cue or cue list number: 1 to 32 digits and
// dots, e.g. "42" or "10.5".
absl::Status CheckCueNumber(std::string_view text);

// `cue` and `list` passed CheckCueNumber(); `list` may be empty: the
// device's own.
Bytes ShowControl(uint8_t device_id, MscFormat format, MscCommand command,
                  std::string_view cue, std::string_view list);

// The rates of MTC, as its messages encode them. The fourth, 30 fps
// drop-frame, cannot come from WSC.
enum class MtcRate : uint8_t { k24 = 0, k25 = 1, k30 = 3 };

int FramesPerSecond(MtcRate rate);

struct Timecode {
  uint8_t hours;
  uint8_t minutes;
  uint8_t seconds;
  uint8_t frames;
  MtcRate rate;

  friend bool operator==(const Timecode&, const Timecode&) = default;
};

// Frames since 00:00:00:00.
int FrameNumber(const Timecode& time);

// The time at once, for a locate; does not make a receiver run.
Bytes FullFrame(const Timecode& time);

// One eighth (`piece` 0-7) of the time. A receiver that runs gets four per
// frame.
Bytes QuarterFrame(const Timecode& time, int piece);

}  // namespace wsc_server::midi

#endif  // WSC_SERVER_SRC_MIDI_MIDI_H_

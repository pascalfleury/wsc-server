#include "src/midi/midi.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "absl/status/status.h"

namespace wsc_server::midi {
namespace {

constexpr uint8_t kSysExStart = 0xF0;
constexpr uint8_t kSysExEnd = 0xF7;
constexpr uint8_t kRealTime = 0x7F;  // universal real-time SysEx
constexpr uint8_t kQuarterFrame = 0xF1;
constexpr size_t kMaxCueNumber = 32;

uint8_t HoursAndRate(const Timecode& time) {
  return static_cast<uint8_t>((static_cast<uint8_t>(time.rate) << 5) |
                              time.hours);
}

}  // namespace

Bytes ChannelMessage(Kind kind, uint8_t channel, uint8_t number,
                     uint8_t value) {
  const auto status =
      static_cast<uint8_t>(static_cast<uint8_t>(kind) | (channel - 1));
  if (kind == Kind::kProgramChange) return {status, number};
  return {status, number, value};
}

absl::Status CheckCueNumber(std::string_view text) {
  if (text.empty() || text.size() > kMaxCueNumber ||
      text.find_first_not_of("0123456789.") != std::string_view::npos) {
    return absl::InvalidArgumentError(
        "an MSC cue number is 1 to 32 digits and dots");
  }
  return absl::OkStatus();
}

Bytes ShowControl(uint8_t device_id, MscFormat format, MscCommand command,
                  std::string_view cue, std::string_view list) {
  Bytes out = {kSysExStart,
               kRealTime,
               device_id,
               0x02,  // sub-ID 1: MSC
               static_cast<uint8_t>(format),
               static_cast<uint8_t>(command)};
  out.insert(out.end(), cue.begin(), cue.end());
  if (!list.empty()) {
    out.push_back(0x00);
    out.insert(out.end(), list.begin(), list.end());
  }
  out.push_back(kSysExEnd);
  return out;
}

int FramesPerSecond(MtcRate rate) {
  switch (rate) {
    case MtcRate::k24:
      return 24;
    case MtcRate::k25:
      return 25;
    case MtcRate::k30:
      break;
  }
  return 30;
}

int FrameNumber(const Timecode& time) {
  return ((time.hours * 60 + time.minutes) * 60 + time.seconds) *
             FramesPerSecond(time.rate) +
         time.frames;
}

Bytes FullFrame(const Timecode& time) {
  return {kSysExStart, kRealTime,          kRealTime,    0x01,
          0x01,        HoursAndRate(time), time.minutes, time.seconds,
          time.frames, kSysExEnd};
}

Bytes QuarterFrame(const Timecode& time, int piece) {
  const std::array<uint8_t, 4> fields = {time.frames, time.seconds,
                                         time.minutes, HoursAndRate(time)};
  const uint8_t field = fields[static_cast<size_t>(piece / 2)];
  const int nibble = piece % 2 == 0 ? field & 0x0F : field >> 4;
  return {kQuarterFrame, static_cast<uint8_t>((piece << 4) | nibble)};
}

}  // namespace wsc_server::midi

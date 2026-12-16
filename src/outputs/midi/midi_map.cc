#include "src/outputs/midi/midi_map.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc/address.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc/wire.h"
#include "src/midi/midi.h"
#include "src/outputs/target_map.h"

namespace wsc_server {
namespace {

constexpr int kMaxData = 127;

absl::Status Invalid(std::string_view message) {
  return wsc::Error(wsc::ErrorCode::kValidationFailed, message);
}

absl::Status NoIndex() { return Invalid("the address has too few numbers"); }

absl::StatusOr<uint8_t> FromInt(int64_t value) {
  if (value < 0 || value > kMaxData) {
    return Invalid("a MIDI value is an integer from 0 to 127");
  }
  return static_cast<uint8_t>(value);
}

absl::StatusOr<uint8_t> FromFloat(double value, midi::Kind kind) {
  if (kind == midi::Kind::kProgramChange) {
    return Invalid("a MIDI program is an integer from 0 to 127");
  }
  if (!(value >= 0 && value <= 1)) {  // or NaN
    return Invalid("a MIDI value is a float from 0 to 1");
  }
  return static_cast<uint8_t>(std::lround(value * kMaxData));
}

}  // namespace

midi::MscFormat MscFormatOf(uint8_t domain) {
  using enum midi::MscFormat;
  switch (domain) {
    case wsc::token::kLighting:
      return kLighting;
    case wsc::token::kAudio:
      return kSound;
    case wsc::token::kVideo:
      return kVideo;
    case wsc::token::kMotion:
      return kMachinery;
    case wsc::token::kEnv:
      return kProcessControl;
    default:
      return kAll;
  }
}

absl::StatusOr<ChannelTarget> Resolve(const ChannelTarget& target,
                                      std::span<const uint16_t> indices) {
  ChannelTarget out = target;
  if (!out.channel) {
    if (indices.empty()) return NoIndex();
    if (indices.front() < 1 || indices.front() > 16) {
      return Invalid(absl::StrCat(indices.front(), " is no MIDI channel"));
    }
    out.channel = static_cast<uint8_t>(indices.front());
    indices = indices.subspan(1);
  }
  if (!out.number) {
    if (indices.empty()) return NoIndex();
    if (indices.front() > kMaxData) {
      return Invalid(absl::StrCat(indices.front(), " is above 127"));
    }
    out.number = static_cast<uint8_t>(indices.front());
  }
  return out;
}

absl::StatusOr<MscTarget> Resolve(const MscTarget& target,
                                  std::span<const uint16_t> indices) {
  MscTarget out{.device_id = target.device_id,
                .format = target.format,
                .list = {},
                .cue = {}};
  FillTemplate(target.list, indices, {}, out.list);
  FillTemplate(target.cue, indices, {}, out.cue);
  absl::Status numbers = midi::CheckCueNumber(out.cue);
  if (numbers.ok() && !target.list.empty()) {
    numbers = midi::CheckCueNumber(out.list);
  }
  if (!numbers.ok()) return Invalid(numbers.message());
  return out;
}

std::optional<midi::MscCommand> ToMscCommand(wsc::CueAction action) {
  switch (action) {
    case wsc::CueAction::kLoad:
      return midi::MscCommand::kLoad;
    case wsc::CueAction::kStart:
      return midi::MscCommand::kGo;
    case wsc::CueAction::kStop:
    case wsc::CueAction::kPause:
      return midi::MscCommand::kStop;
    case wsc::CueAction::kResume:
      return midi::MscCommand::kResume;
    case wsc::CueAction::kRelease:
      return midi::MscCommand::kGoOff;
  }
  return std::nullopt;
}

absl::StatusOr<uint8_t> ToMidiValue(const wsc::ControlParam& param,
                                    midi::Kind kind) {
  wsc::Reader in(param.value);
  switch (param.type) {
    case wsc::ValueType::kU8:
      return FromInt(in.U8());
    case wsc::ValueType::kU16:
      return FromInt(in.U16());
    case wsc::ValueType::kU32:
      return FromInt(in.U32());
    case wsc::ValueType::kU64:
    case wsc::ValueType::kI64:  // above 2^63 reads as negative: refused too
      return FromInt(std::bit_cast<int64_t>(in.U64()));
    case wsc::ValueType::kI8:
      return FromInt(std::bit_cast<int8_t>(in.U8()));
    case wsc::ValueType::kI16:
      return FromInt(std::bit_cast<int16_t>(in.U16()));
    case wsc::ValueType::kI32:
      return FromInt(std::bit_cast<int32_t>(in.U32()));
    case wsc::ValueType::kF32:
      return FromFloat(std::bit_cast<float>(in.U32()), kind);
    case wsc::ValueType::kF64:
      return FromFloat(std::bit_cast<double>(in.U64()), kind);
    case wsc::ValueType::kBool:
      return FromFloat(in.U8() != 0 ? 1 : 0, kind);
    case wsc::ValueType::kString:
      return Invalid("a string is no MIDI value");
  }
  return Invalid("unknown value type");
}

absl::StatusOr<midi::Timecode> ToMtc(const wsc::StreamTimecode& time) {
  midi::Timecode out{.hours = time.hours,
                     .minutes = time.minutes,
                     .seconds = time.seconds,
                     .frames = time.frames,
                     .rate = midi::MtcRate::k30};
  if (time.hours > 23 || time.minutes > 59 || time.seconds > 59 ||
      time.frames >= time.rate) {
    return Invalid("no such time");
  }
  switch (time.rate) {
    case 24:
      out.rate = midi::MtcRate::k24;
      return out;
    case 25:
      out.rate = midi::MtcRate::k25;
      return out;
    case 30:
      return out;
    case 60:
      out.frames /= 2;
      return out;
    default:
      return Invalid("MTC has only 24, 25, 30 and 60 frames per second");
  }
}

}  // namespace wsc_server

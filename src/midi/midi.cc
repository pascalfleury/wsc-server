#include "src/midi/midi.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "absl/status/status.h"

namespace wsc_server::midi {
namespace {

constexpr uint8_t kSysExStart = 0xF0;
constexpr uint8_t kSysExEnd = 0xF7;
constexpr uint8_t kRealTime = 0x7F;  // universal real-time SysEx
constexpr uint8_t kNonRealTime = 0x7E;
constexpr uint8_t kInquiry = 0x06;  // sub-ID 1, and its sub-ID 2:
constexpr uint8_t kIdentityRequest = 0x01;
constexpr uint8_t kIdentityReply = 0x02;
constexpr uint8_t kQuarterFrame = 0xF1;
constexpr size_t kMaxCueNumber = 32;
constexpr uint8_t kMsc = 0x02;  // sub-ID 1
constexpr uint8_t kTimedGo = 0x04;

uint8_t HoursAndRate(const Timecode& time) {
  return static_cast<uint8_t>((static_cast<uint8_t>(time.rate) << 5) |
                              time.hours);
}

std::optional<MscCommand> CommandOf(uint8_t byte) {
  switch (const auto command = static_cast<MscCommand>(byte)) {
    case MscCommand::kGo:
    case MscCommand::kStop:
    case MscCommand::kResume:
    case MscCommand::kLoad:
    case MscCommand::kGoOff:
      return command;
  }
  if (byte == kTimedGo) return MscCommand::kGo;
  return std::nullopt;
}

// Takes the text up to the next 0 byte, or all of it.
std::string TakeText(std::span<const uint8_t>& bytes) {
  const auto end = std::ranges::find(bytes, 0);
  std::string text(bytes.begin(), end);
  const size_t used = text.size() + (end != bytes.end() ? 1 : 0);
  bytes = bytes.subspan(used);
  return text;
}

bool IsCueNumber(std::string_view text) {
  return text.empty() || CheckCueNumber(text).ok();
}

std::optional<Event> DecodeShowControl(std::span<const uint8_t> message) {
  // F0 7F <device> 02 <format> <command> ... F7
  if (message.size() < 7 || message[1] != kRealTime || message[3] != kMsc ||
      message.back() != kSysExEnd) {
    return std::nullopt;
  }
  const std::optional<MscCommand> command = CommandOf(message[5]);
  if (!command) return std::nullopt;
  std::span<const uint8_t> data = message.subspan(6, message.size() - 7);
  if (message[5] == kTimedGo) {
    constexpr size_t kTimeSize = 5;
    if (data.size() < kTimeSize) return std::nullopt;
    data = data.subspan(kTimeSize);
  }
  ShowControlEvent event{.device_id = message[2],
                         .format = static_cast<MscFormat>(message[4]),
                         .command = *command,
                         .cue = TakeText(data),
                         .list = {}};
  event.list = TakeText(data);
  if (!IsCueNumber(event.cue) || !IsCueNumber(event.list)) return std::nullopt;
  return event;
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
               kMsc,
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

std::optional<Event> Decode(std::span<const uint8_t> message) {
  if (message.empty()) return std::nullopt;
  if (message[0] == kSysExStart) return DecodeShowControl(message);
  constexpr uint8_t kNoteOff = 0x80;
  const auto status = static_cast<uint8_t>(message[0] & 0xF0);
  const auto channel = static_cast<uint8_t>((message[0] & 0x0F) + 1);
  const auto is_data = [](uint8_t byte) { return byte < 0x80; };
  if (!std::ranges::all_of(message.subspan(1), is_data)) return std::nullopt;
  if (message.size() == 2 &&
      status == static_cast<uint8_t>(Kind::kProgramChange)) {
    return ChannelEvent{.kind = Kind::kProgramChange,
                        .channel = channel,
                        .number = message[1],
                        .value = 0};
  }
  if (message.size() != 3) return std::nullopt;
  ChannelEvent event{.kind = Kind::kNote,
                     .channel = channel,
                     .number = message[1],
                     .value = message[2]};
  switch (status) {
    case static_cast<uint8_t>(Kind::kNote):
      return event;
    case kNoteOff:
      event.value = 0;  // it was the release velocity
      return event;
    case static_cast<uint8_t>(Kind::kControlChange):
      event.kind = Kind::kControlChange;
      return event;
    default:
      return std::nullopt;
  }
}

Bytes IdentityRequest() {
  return {kSysExStart, kNonRealTime,     0x7F /* every device */,
          kInquiry,    kIdentityRequest, kSysExEnd};
}

std::optional<Identity> DecodeIdentity(std::span<const uint8_t> message) {
  // F0 7E <device> 06 02 <manufacturer, 1 or 3> <family, 2> <model, 2>
  // <version, 4> F7; two-byte numbers have the low 7 bits first.
  constexpr size_t kHeader = 5;
  constexpr size_t kNumbers = 8;
  if (message.size() <= kHeader || message[0] != kSysExStart ||
      message[1] != kNonRealTime || message[3] != kInquiry ||
      message[4] != kIdentityReply || message.back() != kSysExEnd) {
    return std::nullopt;
  }
  const std::span<const uint8_t> data =
      message.subspan(kHeader, message.size() - kHeader - 1);
  const size_t id = !data.empty() && data[0] == 0 ? 3 : 1;
  if (data.size() != id + kNumbers ||
      !std::ranges::all_of(data, [](uint8_t byte) { return byte < 0x80; })) {
    return std::nullopt;
  }
  const std::span<const uint8_t> n = data.subspan(id);
  const std::span<const uint8_t> maker = data.first(id);
  return Identity{.manufacturer = {maker.begin(), maker.end()},
                  .family = static_cast<uint16_t>(n[0] | (n[1] << 7)),
                  .model = static_cast<uint16_t>(n[2] | (n[3] << 7)),
                  .version = {n[4], n[5], n[6], n[7]}};
}

}  // namespace wsc_server::midi

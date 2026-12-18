#include "libwsc/address.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc/error.h"
#include "libwsc/wire.h"

namespace wsc {
namespace {

// The token registry of spec 03, without its special tokens, plus the four
// transport tokens that only the upstream JS SDK defines (0xD5-0xD8).
constexpr auto kTokenNames =
    std::to_array<std::pair<uint8_t, std::string_view>>({
        {0x01, "lighting"},     {0x02, "audio"},       {0x03, "video"},
        {0x04, "motion"},       {0x05, "env"},         {0x06, "network"},
        {0x10, "layer"},        {0x11, "track"},       {0x12, "bus"},
        {0x13, "send"},         {0x14, "group"},       {0x15, "universe"},
        {0x16, "channel"},      {0x17, "fixture"},     {0x18, "clip"},
        {0x19, "cue"},          {0x1A, "scene"},       {0x1B, "device"},
        {0x1C, "effect"},       {0x1D, "axis"},        {0x1E, "zone"},
        {0x1F, "param"},        {0x40, "intensity"},   {0x41, "hue"},
        {0x42, "saturation"},   {0x43, "color_temp"},  {0x44, "red"},
        {0x45, "green"},        {0x46, "blue"},        {0x47, "white"},
        {0x48, "amber"},        {0x49, "uv"},          {0x4A, "pan"},
        {0x4B, "tilt"},         {0x4C, "zoom"},        {0x4D, "focus"},
        {0x4E, "iris"},         {0x4F, "strobe"},      {0x50, "gobo"},
        {0x51, "prism"},        {0x52, "frost"},       {0x53, "shutter"},
        {0x54, "dimmer_curve"}, {0x55, "fade"},        {0x70, "opacity"},
        {0x71, "blend_mode"},   {0x72, "speed"},       {0x73, "position_x"},
        {0x74, "position_y"},   {0x75, "scale"},       {0x76, "rotation"},
        {0x77, "crop_x"},       {0x78, "crop_y"},      {0x79, "crop_w"},
        {0x7A, "crop_h"},       {0x7B, "gamma"},       {0x7C, "contrast"},
        {0x7D, "brightness"},   {0x81, "level"},       {0x82, "gain"},
        {0x83, "mute"},         {0x84, "solo"},        {0x85, "pan_audio"},
        {0x86, "send_level"},   {0x87, "freq"},        {0x88, "band_q"},
        {0x89, "attack"},       {0x8A, "release"},     {0x8B, "threshold"},
        {0x8C, "ratio"},        {0x8D, "pitch"},       {0x8E, "tempo"},
        {0x8F, "loop"},         {0xA0, "position"},    {0xA1, "velocity"},
        {0xA2, "acceleration"}, {0xA3, "torque"},      {0xA4, "home"},
        {0xA5, "limit_min"},    {0xA6, "limit_max"},   {0xA7, "enabled"},
        {0xC0, "density"},      {0xC1, "temperature"}, {0xC2, "pressure"},
        {0xC3, "humidity"},     {0xC4, "flow"},        {0xD0, "trigger"},
        {0xD1, "reset"},        {0xD2, "power"},       {0xD3, "mode_leaf"},
        {0xD4, "value"},        {0xD5, "start"},       {0xD6, "pause"},
        {0xD7, "resume"},       {0xD8, "stop"},
    });

constexpr auto kNameOfToken = [] {
  std::array<std::string_view, 256> names;
  for (const auto& [token, name] : kTokenNames) names[token] = name;
  return names;
}();

// Parses `bytes`, appending segments to `out` when it is not null.
absl::Status Parse(std::span<const uint8_t> bytes, Segments* out) {
  Reader in(bytes);
  size_t count = 0;
  while (in.ok() && in.remaining() > 0) {
    const uint8_t t = in.U8();
    Segment segment;
    if (t == token::kNone) {
      if (in.remaining() != 0) break;  // bytes after the terminator
      return absl::OkStatus();
    }
    if (t == token::kIndex) {
      uint16_t index = in.U8();
      if (in.remaining() > 0 && in.Peek() == token::kIndex) {
        in.U8();
        index = static_cast<uint16_t>((index << 8) | in.U8());
      }
      segment = Segment::Index(index);
    } else if (t == token::kCustom) {
      const std::span<const uint8_t> text = in.Bytes(in.U8());
      segment = Segment::Custom(
          {reinterpret_cast<const char*>(text.data()), text.size()});
    } else {
      segment = Segment::Token(t);
    }
    if (++count > kMaxSegments) {
      return Error(
          ErrorCode::kMalformedPacket,
          absl::StrCat("address has more than ", kMaxSegments, " segments"));
    }
    if (out != nullptr && in.ok()) out->push_back(segment);
  }
  return Error(ErrorCode::kMalformedPacket,
               "address is truncated or not terminated by its last byte");
}

}  // namespace

absl::Status CheckAddress(std::span<const uint8_t> bytes) {
  return Parse(bytes, nullptr);
}

absl::StatusOr<Segments> ParseAddress(std::span<const uint8_t> bytes) {
  Segments segments;
  if (absl::Status status = Parse(bytes, &segments); !status.ok()) {
    return status;
  }
  return segments;
}

absl::StatusOr<size_t> EncodeAddress(std::span<const Segment> segments,
                                     std::span<uint8_t> out) {
  if (segments.size() > kMaxSegments) {
    return absl::InvalidArgumentError(
        absl::StrCat("address has more than ", kMaxSegments, " segments"));
  }
  Writer w(out);
  bool after_index = false;
  for (const Segment& s : segments) {
    switch (s.kind) {
      case Segment::Kind::kToken:
        if (s.token == token::kNone || s.token == token::kIndex ||
            s.token == token::kCustom) {
          return absl::InvalidArgumentError(
              "0x00, 0x80 and 0xFE are not named tokens");
        }
        w.U8(s.token);
        break;
      case Segment::Kind::kIndex:
        if (after_index) {
          return absl::InvalidArgumentError(
              "an index directly after an index reads back as one u16 index");
        }
        w.U8(token::kIndex);
        if (s.index > 0xFF) {
          w.U8(static_cast<uint8_t>(s.index >> 8));
          w.U8(token::kIndex);
        }
        w.U8(static_cast<uint8_t>(s.index));
        break;
      case Segment::Kind::kCustom:
        if (s.text.size() > 0xFF) {
          return absl::InvalidArgumentError("custom segment exceeds 255 bytes");
        }
        w.U8(token::kCustom);
        w.U8(static_cast<uint8_t>(s.text.size()));
        w.Bytes(s.text);
        break;
    }
    after_index = s.kind == Segment::Kind::kIndex;
  }
  w.U8(token::kNone);
  if (!w.ok()) return absl::ResourceExhaustedError("address buffer too small");
  return w.written();
}

std::string_view TokenName(uint8_t token) { return kNameOfToken[token]; }

void AppendText(const Segment& segment, std::string& out) {
  switch (segment.kind) {
    case Segment::Kind::kToken:
      if (const std::string_view name = TokenName(segment.token);
          !name.empty()) {
        absl::StrAppend(&out, name);
      } else {
        absl::StrAppend(&out, "0x", absl::Hex(segment.token, absl::kZeroPad2));
      }
      break;
    case Segment::Kind::kIndex:
      absl::StrAppend(&out, segment.index);
      break;
    case Segment::Kind::kCustom:
      absl::StrAppend(&out, segment.text);
      break;
  }
}

}  // namespace wsc

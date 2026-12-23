#include "src/common/address_pattern.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/ascii.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "libwsc/address.h"

namespace wsc_server {
namespace {

constexpr std::string_view kIndex = "INDEX";

}  // namespace

// Whether the pattern part `part` stands for `segment`.
bool AddressPattern::Matches(const Part& part, const wsc::Segment& segment) {
  switch (segment.kind) {
    case wsc::Segment::Kind::kIndex:
      return part.text == kIndex || part.number == segment.index;
    case wsc::Segment::Kind::kCustom:
      return part.text != kIndex && part.text == segment.text;
    case wsc::Segment::Kind::kToken:
      return part.text == wsc::TokenName(segment.token);
  }
  return false;
}

std::optional<uint16_t> ParseIndex(std::string_view text) {
  uint32_t index = 0;
  if (text.empty() || !std::ranges::all_of(text, absl::ascii_isdigit) ||
      !absl::SimpleAtoi(text, &index) || index > 0xFFFF) {
    return std::nullopt;
  }
  return static_cast<uint16_t>(index);
}

bool AddressPattern::IsDomain(std::string_view part) {
  for (uint8_t t = wsc::token::kFirstDomain; t <= wsc::token::kLastDomain;
       ++t) {
    if (wsc::TokenName(t) == part) return true;
  }
  return false;
}

absl::StatusOr<AddressPattern> AddressPattern::Parse(std::string_view text) {
  AddressPattern pattern;
  for (const std::string_view part : absl::StrSplit(text, '.')) {
    if (part.empty()) {
      return absl::InvalidArgumentError(
          absl::StrCat("\"", text, "\" has an empty part"));
    }
    uint32_t number = 0;
    pattern.parts_.push_back({.text = std::string(part),
                              .number = absl::SimpleAtoi(part, &number)
                                            ? std::optional(number)
                                            : std::nullopt});
  }
  if (!IsDomain(pattern.parts_.front().text)) {
    return absl::InvalidArgumentError(absl::StrCat(
        "\"", text,
        "\" does not begin with lighting, audio, video, motion, env or "
        "network"));
  }
  return pattern;
}

std::optional<AddressPattern::Indices> AddressPattern::Match(
    std::span<const wsc::Segment> address) const {
  if (address.size() != parts_.size()) return std::nullopt;
  Indices indices;
  for (size_t i = 0; i < parts_.size(); ++i) {
    if (!Matches(parts_[i], address[i])) return std::nullopt;
    if (parts_[i].text == kIndex) indices.push_back(address[i].index);
  }
  return indices;
}

std::optional<AddressPattern::Indices> AddressPattern::MatchText(
    std::string_view text) const {
  const std::vector<std::string_view> parts = absl::StrSplit(text, '.');
  if (parts.size() != parts_.size()) return std::nullopt;
  Indices indices;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (parts_[i].text == kIndex) {
      const std::optional<uint16_t> index = ParseIndex(parts[i]);
      if (!index) return std::nullopt;
      indices.push_back(*index);
    } else if (parts_[i].text != parts[i]) {
      return std::nullopt;
    }
  }
  return indices;
}

std::string AddressPattern::Fill(std::span<const uint16_t> indices) const {
  std::string text;
  for (const Part& part : parts_) {
    if (!text.empty()) text += '.';
    if (part.text == kIndex && !indices.empty()) {
      absl::StrAppend(&text, indices.front());
      indices = indices.subspan(1);
    } else {
      text += part.text;
    }
  }
  return text;
}

size_t AddressPattern::index_count() const {
  return static_cast<size_t>(std::ranges::count(parts_, kIndex, &Part::text));
}

}  // namespace wsc_server

#include "src/outputs/address_pattern.h"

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

// Whether the pattern part `part` stands for `segment`.
bool Matches(std::string_view part, const wsc::Segment& segment) {
  switch (segment.kind) {
    case wsc::Segment::Kind::kIndex: {
      uint32_t index = 0;
      return part == kIndex ||
             (absl::SimpleAtoi(part, &index) && index == segment.index);
    }
    case wsc::Segment::Kind::kCustom:
      return part != kIndex && part == segment.text;
    case wsc::Segment::Kind::kToken:
      return part == wsc::TokenName(segment.token);
  }
  return false;
}

}  // namespace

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
  pattern.parts_ = absl::StrSplit(text, '.');
  if (std::ranges::any_of(pattern.parts_, &std::string::empty)) {
    return absl::InvalidArgumentError(
        absl::StrCat("\"", text, "\" has an empty part"));
  }
  if (!IsDomain(pattern.parts_.front())) {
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
    if (parts_[i] == kIndex) indices.push_back(address[i].index);
  }
  return indices;
}

std::optional<AddressPattern::Indices> AddressPattern::MatchText(
    std::string_view text) const {
  const std::vector<std::string_view> parts = absl::StrSplit(text, '.');
  if (parts.size() != parts_.size()) return std::nullopt;
  Indices indices;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (parts_[i] == kIndex) {
      const std::optional<uint16_t> index = ParseIndex(parts[i]);
      if (!index) return std::nullopt;
      indices.push_back(*index);
    } else if (parts_[i] != parts[i]) {
      return std::nullopt;
    }
  }
  return indices;
}

std::string AddressPattern::Fill(std::span<const uint16_t> indices) const {
  std::string text;
  for (const std::string& part : parts_) {
    if (!text.empty()) text += '.';
    if (part == kIndex && !indices.empty()) {
      absl::StrAppend(&text, indices.front());
      indices = indices.subspan(1);
    } else {
      text += part;
    }
  }
  return text;
}

size_t AddressPattern::index_count() const {
  return static_cast<size_t>(std::ranges::count(parts_, kIndex));
}

}  // namespace wsc_server

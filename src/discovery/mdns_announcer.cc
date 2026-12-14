#include "src/discovery/mdns_announcer.h"

#include <cstddef>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"

namespace wsc_server {
namespace {

constexpr size_t kMaxLabel = 63;
constexpr size_t kMaxTxtEntry = 255;

// `text` cut to at most `max` bytes, before a UTF-8 continuation byte.
std::string_view CutUtf8(std::string_view text, size_t max) {
  if (text.size() <= max) return text;
  size_t end = max;
  while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) {
    --end;
  }
  return text.substr(0, end);
}

}  // namespace

std::string InstanceName(std::string_view name) {
  return std::string(CutUtf8(name, kMaxLabel));
}

TxtEntries Txt(const Announcement& announcement) {
  TxtEntries txt = {{"id", announcement.id},
                    {"name", announcement.name},
                    {"ver", announcement.version},
                    {"outputs", absl::StrJoin(announcement.outputs, ",")},
                    {"api", absl::StrCat(announcement.api_port)}};
  for (auto& [key, value] : txt) {
    value = std::string(CutUtf8(value, kMaxTxtEntry - key.size() - 1));
  }
  return txt;
}

std::string EncodeTxt(
    std::span<const std::pair<std::string, std::string>> txt) {
  std::string record;
  for (const auto& [key, value] : txt) {
    const std::string entry = absl::StrCat(key, "=", value);
    record += static_cast<char>(entry.size());
    record += entry;
  }
  return record;
}

}  // namespace wsc_server

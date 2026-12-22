#include "src/config/json_pointer.h"

#include <algorithm>
#include <span>
#include <string>
#include <string_view>

#include "absl/status/status.h"
#include "absl/strings/str_cat.h"
#include "src/common/json_text.h"

namespace wsc_server::config {

absl::StatusOr<Pointer> ParsePointer(std::string_view text) {
  Pointer tokens;
  if (text.empty()) return tokens;
  if (text.front() != '/') {
    return absl::InvalidArgumentError(
        absl::StrCat("JSON Pointer \"", text, "\" does not start with '/'"));
  }
  if (!IsUtf8(text)) {
    return absl::InvalidArgumentError("the JSON Pointer is not UTF-8");
  }
  std::string token;
  for (size_t i = 1; i <= text.size(); ++i) {
    if (i == text.size() || text[i] == '/') {
      tokens.push_back(std::move(token));
      token.clear();
    } else if (text[i] == '~') {
      const char next = i + 1 < text.size() ? text[i + 1] : '\0';
      if (next != '0' && next != '1') {
        return absl::InvalidArgumentError(
            absl::StrCat("JSON Pointer \"", text, "\" has a bad '~' escape"));
      }
      token += next == '0' ? '~' : '/';
      ++i;
    } else {
      token += text[i];
    }
  }
  return tokens;
}

std::string FormatPointer(std::span<const std::string> tokens) {
  std::string text;
  for (const std::string& token : tokens) {
    text += '/';
    for (const char c : token) {
      if (c == '~') {
        text += "~0";
      } else if (c == '/') {
        text += "~1";
      } else {
        text += c;
      }
    }
  }
  return text;
}

bool StartsWith(std::span<const std::string> tokens,
                std::span<const std::string> prefix) {
  return prefix.size() <= tokens.size() &&
         std::equal(prefix.begin(), prefix.end(), tokens.begin());
}

bool Related(std::span<const std::string> a, std::span<const std::string> b) {
  return StartsWith(a, b) || StartsWith(b, a);
}

const Json* Find(const Json& root, std::span<const std::string> tokens) {
  const Json* node = &root;
  for (const std::string& token : tokens) {
    if (!node->is_object()) return nullptr;
    const auto it = node->find(token);
    if (it == node->end()) return nullptr;
    node = &*it;
  }
  return node;
}

Json& Make(Json& root, std::span<const std::string> tokens) {
  Json* node = &root;
  for (const std::string& token : tokens) {
    if (!node->is_object()) *node = Json::object();
    node = &(*node)[token];
  }
  return *node;
}

}  // namespace wsc_server::config

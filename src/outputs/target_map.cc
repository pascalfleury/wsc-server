#include "src/outputs/target_map.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "absl/strings/str_cat.h"
#include "absl/strings/strip.h"
#include "libwsc/address.h"
#include "libwsc/types.h"

namespace wsc_server {

std::string_view ActionName(wsc::CueAction action) {
  switch (action) {
    case wsc::CueAction::kLoad:
      return "load";
    case wsc::CueAction::kStart:
      return "start";
    case wsc::CueAction::kStop:
      return "stop";
    case wsc::CueAction::kPause:
      return "pause";
    case wsc::CueAction::kResume:
      return "resume";
    case wsc::CueAction::kRelease:
      return "release";
  }
  return {};
}

bool IsMachine(const wsc::Segments& address) {
  return !address.empty() &&
         address.front().kind == wsc::Segment::Kind::kToken &&
         (address.front().token == wsc::token::kMotion ||
          address.front().token == wsc::token::kEnv);
}

void FillTemplate(std::string_view text, std::span<const uint16_t>& indices,
                  std::string_view action, std::string& out) {
  while (!text.empty()) {
    const size_t literal = text.find('{');
    absl::StrAppend(&out, text.substr(0, literal));
    if (literal == std::string_view::npos) return;
    text.remove_prefix(literal);
    if (!indices.empty() && absl::ConsumePrefix(&text, "{index}")) {
      absl::StrAppend(&out, indices.front());
      indices = indices.subspan(1);
    } else if (absl::ConsumePrefix(&text, "{action}")) {
      absl::StrAppend(&out, action);
    } else {
      return;
    }
  }
}

}  // namespace wsc_server

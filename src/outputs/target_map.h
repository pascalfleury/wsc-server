#ifndef WSC_SERVER_SRC_OUTPUTS_TARGET_MAP_H_
#define WSC_SERVER_SRC_OUTPUTS_TARGET_MAP_H_

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "libwsc/address.h"
#include "libwsc/types.h"

// What the target maps of the outputs (D-24) have in common.
namespace wsc_server {

inline constexpr std::array kCueActions = {
    wsc::CueAction::kLoad,  wsc::CueAction::kStart,  wsc::CueAction::kStop,
    wsc::CueAction::kPause, wsc::CueAction::kResume, wsc::CueAction::kRelease};

// "load", "start", ...; empty for an unknown action.
std::string_view ActionName(wsc::CueAction action);

// Motion and env targets move or burn something: one source at a time, and
// never without a loss action (F-26, F-29).
bool IsMachine(const wsc::Segments& address);

// Appends `text` to `out`: each {index} takes the next of `indices`, which
// loses it, and {action} is `action`. Stops at any other brace, and at an
// {index} without an index.
void FillTemplate(std::string_view text, std::span<const uint16_t>& indices,
                  std::string_view action, std::string& out);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_TARGET_MAP_H_

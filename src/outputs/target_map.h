#ifndef WSC_SERVER_SRC_OUTPUTS_TARGET_MAP_H_
#define WSC_SERVER_SRC_OUTPUTS_TARGET_MAP_H_

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "libwsc/address.h"
#include "libwsc/types.h"
#include "src/common/address_pattern.h"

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

// What FillTemplate() put into a template.
struct TemplateFields {
  AddressPattern::Indices indices;
  std::optional<wsc::CueAction> action;
};

// The fields of `filled`, which the template `text` became; nullopt when it
// did not come from it.
std::optional<TemplateFields> MatchTemplate(std::string_view text,
                                            std::string_view filled);

// The entry of an output's map that a message takes, with the indices in the
// message's address.
template <typename Mapping>
struct MapMatch {
  const Mapping* mapping;
  AddressPattern::Indices indices;
};

// The first entry for `address`, among those that fits(entry): of a cue with
// `action`, or of a parameter without one.
template <typename Mapping>
std::optional<MapMatch<Mapping>> FindMapping(
    const std::vector<Mapping>& map, const wsc::Segments& address,
    std::optional<wsc::CueAction> action, auto fits) {
  for (const Mapping& mapping : map) {
    if (mapping.cue != action.has_value()) continue;
    if (mapping.action && mapping.action != action) continue;
    if (!fits(mapping)) continue;
    if (auto indices = mapping.address.Match(address)) {
      return MapMatch<Mapping>{.mapping = &mapping,
                               .indices = *std::move(indices)};
    }
  }
  return std::nullopt;
}

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_OUTPUTS_TARGET_MAP_H_

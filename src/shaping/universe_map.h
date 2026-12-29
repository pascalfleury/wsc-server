#ifndef WSC_SERVER_SRC_SHAPING_UNIVERSE_MAP_H_
#define WSC_SERVER_SRC_SHAPING_UNIVERSE_MAP_H_

#include <cstdint>
#include <map>

#include "absl/container/flat_hash_map.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc/error.h"

namespace wsc_server {

// The numbers under which an output sends the universes of the consoles
// (D-53): by universe, where they differ.
class UniverseMap {
 public:
  UniverseMap() = default;
  // No two universes in `send_as` have the same number.
  explicit UniverseMap(const std::map<uint16_t, uint16_t>& send_as)
      : send_as_(send_as.begin(), send_as.end()) {
    for (const auto& [universe, number] : send_as) {
      senders_.emplace(number, universe);
    }
  }

  // The number of `universe`; CONFIG_ERROR if another universe has it: a
  // receiver would get the levels of both in turn.
  [[nodiscard]] absl::StatusOr<uint16_t> Of(uint16_t universe) const {
    if (const auto it = send_as_.find(universe); it != send_as_.end()) {
      return it->second;
    }
    if (const auto it = senders_.find(universe); it != senders_.end()) {
      return wsc::Error(
          wsc::ErrorCode::kConfigError,
          absl::StrCat("universe ", universe, " is not sent: universe ",
                       it->second, " is sent as ", universe, " (send_as)"));
    }
    return universe;
  }

 private:
  absl::flat_hash_map<uint16_t, uint16_t> send_as_;
  absl::flat_hash_map<uint16_t, uint16_t> senders_;  // by number
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_SHAPING_UNIVERSE_MAP_H_

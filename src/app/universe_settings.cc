#include "src/app/universe_settings.h"

#include <atomic>
#include <cstdint>

#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "src/config/json_pointer.h"
#include "src/shaping/universe_stream.h"

namespace wsc_server {

using config::Json;

Json UniverseSettings::Schema() const {
  return {{"type", "object"},
          {"description",
           "Per universe, what replaces max_rate_hz, min_rate_hz and "
           "partial_dmx of the output, for example for a device that cannot "
           "keep up. What is left out is the output's."},
          {"x-error-codes", {{"bad_universe", {"key"}}}},
          {"maxProperties", 4096},
          {"additionalProperties",
           {{"type", "object"},
            {"additionalProperties", false},
            {"properties",
             {{"max_rate_hz", max_.Schema()},
              {"min_rate_hz", min_.Schema()},
              {"partial_dmx", partial_.Schema()}}}}}};
}

Json UniverseSettings::Initial() const { return Json::object(); }

void UniverseSettings::Set(const Json& value) {
  const absl::MutexLock lock(mutex_);
  for (const auto& [key, own] : value.items()) {
    int universe = 0;  // checked: a number
    if (absl::SimpleAtoi(key, &universe)) {
      universes_.try_emplace(static_cast<uint16_t>(universe), *this);
    }
  }
  using Own = Partial::Own;
  for (auto& [number, universe] : universes_) {
    const Json own = value.value(absl::StrCat(number), Json::object());
    universe.max.own_hz.store(own.value("max_rate_hz", 0),
                              std::memory_order_relaxed);
    universe.min.own_hz.store(own.value("min_rate_hz", 0),
                              std::memory_order_relaxed);
    Own partial = Own::kNone;
    if (own.contains("partial_dmx")) {
      partial = own["partial_dmx"].get<bool>() ? Own::kOn : Own::kOff;
    }
    universe.partial.own.store(partial, std::memory_order_relaxed);
  }
}

UniversePolicy UniverseSettings::Of(uint16_t universe) {
  const absl::MutexLock lock(mutex_);
  const Universe& own = universes_.try_emplace(universe, *this).first->second;
  return {
      .rates = {.min_send_interval = own.max, .keepalive_interval = own.min},
      .partial_dmx = own.partial};
}

}  // namespace wsc_server

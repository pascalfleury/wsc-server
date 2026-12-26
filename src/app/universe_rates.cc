#include "src/app/universe_rates.h"

#include <atomic>
#include <cstdint>

#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/synchronization/mutex.h"
#include "src/config/json_pointer.h"
#include "src/shaping/policy.h"

namespace wsc_server {

using config::Json;

Json UniverseRates::Schema() const {
  return {
      {"type", "object"},
      {"description",
       "Per universe, the rates that replace max_rate_hz and min_rate_hz "
       "of the output, for a device that cannot keep up. A rate that is "
       "left out is the output's."},
      {"x-error-codes", {{"bad_universe", {"key"}}}},
      {"maxProperties", 4096},
      {"additionalProperties",
       {{"type", "object"},
        {"additionalProperties", false},
        {"properties",
         {{"max_rate_hz", max_.Schema()}, {"min_rate_hz", min_.Schema()}}}}}};
}

Json UniverseRates::Initial() const { return Json::object(); }

void UniverseRates::Set(const Json& value) {
  const absl::MutexLock lock(mutex_);
  for (const auto& [key, rates] : value.items()) {
    int universe = 0;  // checked: a number
    if (absl::SimpleAtoi(key, &universe)) {
      universes_.try_emplace(static_cast<uint16_t>(universe), max_, min_);
    }
  }
  for (auto& [universe, rates] : universes_) {
    const Json own = value.value(absl::StrCat(universe), Json::object());
    rates.max.own_hz.store(own.value("max_rate_hz", 0),
                           std::memory_order_relaxed);
    rates.min.own_hz.store(own.value("min_rate_hz", 0),
                           std::memory_order_relaxed);
  }
}

RateLimits UniverseRates::Of(uint16_t universe) {
  const absl::MutexLock lock(mutex_);
  const Rates& rates =
      universes_.try_emplace(universe, max_, min_).first->second;
  return {.min_send_interval = rates.max, .keepalive_interval = rates.min};
}

}  // namespace wsc_server

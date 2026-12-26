#ifndef WSC_SERVER_SRC_APP_UNIVERSE_RATES_H_
#define WSC_SERVER_SRC_APP_UNIVERSE_RATES_H_

#include <atomic>
#include <cstdint>
#include <map>
#include <string_view>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc_server/value.h"
#include "src/config/json_pointer.h"
#include "src/config/param.h"
#include "src/shaping/policy.h"

namespace wsc_server {

// The rates of single universes (F-24), which replace those of their output:
// {"3": {"max_rate_hz": 20, "min_rate_hz": 2}}. An entry may have one of them.
class UniverseRates final : public config::LiveParam {
 public:
  // `max` and `min`, the rates of the output, must outlive this.
  UniverseRates(std::vector<config::LiveParam*>& all, std::string_view path,
                const config::RateParam& max, const config::RateParam& min)
      : LiveParam(all, path), max_(max), min_(min) {}

  [[nodiscard]] config::Json Schema() const override;
  [[nodiscard]] config::Json Initial() const override;
  void Set(const config::Json& value) override;

  // The rates of `universe`, which follow both settings. This must outlive
  // them. Thread-safe.
  [[nodiscard]] RateLimits Of(uint16_t universe);

 private:
  // One rate of a universe. Reading it takes no lock.
  struct Rate final : Value<absl::Duration> {
    explicit Rate(const config::RateParam& from_output) : output(from_output) {}
    [[nodiscard]] absl::Duration Get() const override {
      const int hz = own_hz.load(std::memory_order_relaxed);
      return hz > 0 ? absl::Seconds(1) / hz : output.Get();
    }
    const config::RateParam& output;
    std::atomic<int> own_hz = 0;  // 0: the output's
  };
  struct Rates {
    Rates(const config::RateParam& output_max,
          const config::RateParam& output_min)
        : max(output_max), min(output_min) {}
    Rate max;
    Rate min;
  };

  const config::RateParam& max_;
  const config::RateParam& min_;
  absl::Mutex mutex_;
  // Entries stay where they are, and stay: streams point to them.
  std::map<uint16_t, Rates> universes_ ABSL_GUARDED_BY(mutex_);
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_APP_UNIVERSE_RATES_H_

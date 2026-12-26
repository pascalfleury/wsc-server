#ifndef WSC_SERVER_SRC_APP_UNIVERSE_SETTINGS_H_
#define WSC_SERVER_SRC_APP_UNIVERSE_SETTINGS_H_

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
#include "src/shaping/universe_stream.h"

namespace wsc_server {

// The settings of single universes (F-24, F-27), which replace those of their
// output: {"3": {"max_rate_hz": 20, "partial_dmx": true}}. What an entry
// leaves out is the output's.
class UniverseSettings final : public config::LiveParam {
 public:
  // `max`, `min` and `partial`, those of the output, must outlive this.
  UniverseSettings(std::vector<config::LiveParam*>& all, std::string_view path,
                   const config::RateParam& max, const config::RateParam& min,
                   const config::FlagParam& partial)
      : LiveParam(all, path), max_(max), min_(min), partial_(partial) {}

  [[nodiscard]] config::Json Schema() const override;
  [[nodiscard]] config::Json Initial() const override;
  void Set(const config::Json& value) override;

  // The policy of `universe`, which follows both settings. This must outlive
  // it. Thread-safe.
  [[nodiscard]] UniversePolicy Of(uint16_t universe);

 private:
  // Reading these takes no lock.
  struct Rate final : Value<absl::Duration> {
    explicit Rate(const config::RateParam& from_output) : output(from_output) {}
    [[nodiscard]] absl::Duration Get() const override {
      const int hz = own_hz.load(std::memory_order_relaxed);
      return hz > 0 ? absl::Seconds(1) / hz : output.Get();
    }
    const config::RateParam& output;
    std::atomic<int> own_hz = 0;  // 0: the output's
  };
  struct Partial final : Value<bool> {
    explicit Partial(const config::FlagParam& from_output)
        : output(from_output) {}
    [[nodiscard]] bool Get() const override {
      const Own value = own.load(std::memory_order_relaxed);
      return value == Own::kNone ? output.Get() : value == Own::kOn;
    }
    enum class Own : uint8_t { kNone, kOff, kOn };
    const config::FlagParam& output;
    std::atomic<Own> own = Own::kNone;
  };
  struct Universe {
    explicit Universe(const UniverseSettings& settings)
        : max(settings.max_), min(settings.min_), partial(settings.partial_) {}
    Rate max;
    Rate min;
    Partial partial;
  };

  const config::RateParam& max_;
  const config::RateParam& min_;
  const config::FlagParam& partial_;
  absl::Mutex mutex_;
  // Entries stay where they are, and stay: streams point to them.
  std::map<uint16_t, Universe> universes_ ABSL_GUARDED_BY(mutex_);
};

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_APP_UNIVERSE_SETTINGS_H_

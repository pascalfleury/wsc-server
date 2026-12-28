#ifndef WSC_SERVER_SRC_CONFIG_PARAM_H_
#define WSC_SERVER_SRC_CONFIG_PARAM_H_

#include <atomic>
#include <concepts>
#include <string_view>
#include <utility>
#include <vector>

#include "absl/base/thread_annotations.h"
#include "absl/synchronization/mutex.h"
#include "absl/time/time.h"
#include "libwsc_server/value.h"
#include "src/config/json_pointer.h"

namespace wsc_server::config {

// A setting that applies while the server runs (D-48), declared once: its
// schema and default come from here.
class LiveParam {
 public:
  // Adds itself to `all`; `path` is "/<node>/<key>".
  LiveParam(std::vector<LiveParam*>& all, std::string_view path) : path_(path) {
    all.push_back(this);
  }
  LiveParam(const LiveParam&) = delete;
  LiveParam& operator=(const LiveParam&) = delete;

  // The path of its ConfigNode, and its key there.
  [[nodiscard]] std::string_view node() const {
    return path_.substr(0, path_.rfind('/'));
  }
  [[nodiscard]] std::string_view key() const {
    return path_.substr(path_.rfind('/') + 1);
  }
  [[nodiscard]] virtual Json Schema() const = 0;
  [[nodiscard]] virtual Json Initial() const = 0;
  // `value` has passed the schema.
  virtual void Set(const Json& value) = 0;

 protected:
  ~LiveParam() = default;

 private:
  const std::string_view path_;
};

// An integer.
class NumberParam : public LiveParam {
 public:
  struct Spec {
    std::string_view path;
    int initial;
    int min;
    int max;
    std::string_view description;
    std::string_view unit = "";  // "x-unit" of the schema; empty: a count
  };

  NumberParam(std::vector<LiveParam*>& all, const Spec& spec)
      : LiveParam(all, spec.path), spec_(spec), number_(spec.initial) {}

  [[nodiscard]] Json Schema() const override {
    Json schema = {{"type", "integer"},
                   {"minimum", spec_.min},
                   {"maximum", spec_.max},
                   {"description", spec_.description}};
    if (!spec_.unit.empty()) schema["x-unit"] = spec_.unit;
    return schema;
  }
  [[nodiscard]] Json Initial() const override { return spec_.initial; }
  void Set(const Json& value) override {
    number_.store(value.get<int>(), std::memory_order_relaxed);
  }

 protected:
  ~NumberParam() = default;
  [[nodiscard]] int number() const {
    return number_.load(std::memory_order_relaxed);
  }

 private:
  const Spec spec_;
  std::atomic<int> number_;
};

// T: an integer, or a type such as absl::Duration that is `unit` times it.
template <typename T>
class Param final : public NumberParam, public Value<T> {
 public:
  Param(std::vector<LiveParam*>& all, const Spec& spec)
    requires std::integral<T>
      : NumberParam(all, spec), unit_(1) {}
  Param(std::vector<LiveParam*>& all, T unit, const Spec& spec)
      : NumberParam(all, spec), unit_(unit) {}

  [[nodiscard]] T Get() const override {
    if constexpr (std::integral<T>) {
      return static_cast<T>(number()) * unit_;
    } else {
      return number() * unit_;
    }
  }

 private:
  const T unit_;
};

// On or off.
class FlagParam final : public LiveParam, public Value<bool> {
 public:
  struct Spec {
    std::string_view path;
    bool initial;
    std::string_view description;
  };

  FlagParam(std::vector<LiveParam*>& all, const Spec& spec)
      : LiveParam(all, spec.path), spec_(spec), on_(spec.initial) {}

  [[nodiscard]] Json Schema() const override {
    return {{"type", "boolean"}, {"description", spec_.description}};
  }
  [[nodiscard]] Json Initial() const override { return spec_.initial; }
  void Set(const Json& value) override {
    on_.store(value.get<bool>(), std::memory_order_relaxed);
  }
  [[nodiscard]] bool Get() const override {
    return on_.load(std::memory_order_relaxed);
  }

 private:
  const Spec spec_;
  std::atomic<bool> on_;
};

// Messages a second, read as the time between two of them; 0 as none.
class RateParam final : public NumberParam, public Value<absl::Duration> {
 public:
  using NumberParam::NumberParam;

  [[nodiscard]] absl::Duration Get() const override {
    const int hz = number();
    return hz > 0 ? absl::Seconds(1) / hz : absl::ZeroDuration();
  }
};

// Any other value that a Json converts to, such as a text.
template <typename T>
class ValueParam final : public LiveParam, public Value<T> {
 public:
  struct Spec {
    std::string_view path;
    T initial;
    Json schema;
  };

  ValueParam(std::vector<LiveParam*>& all, Spec spec)
      : LiveParam(all, spec.path),
        spec_(std::move(spec)),
        value_(spec_.initial) {}

  [[nodiscard]] Json Schema() const override { return spec_.schema; }
  [[nodiscard]] Json Initial() const override { return spec_.initial; }
  void Set(const Json& value) override {
    const absl::MutexLock lock(mutex_);
    value_ = value.get<T>();
  }
  [[nodiscard]] T Get() const override {
    const absl::MutexLock lock(mutex_);
    return value_;
  }

 private:
  const Spec spec_;
  mutable absl::Mutex mutex_;
  T value_ ABSL_GUARDED_BY(mutex_);
};

}  // namespace wsc_server::config

#endif  // WSC_SERVER_SRC_CONFIG_PARAM_H_

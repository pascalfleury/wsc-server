#ifndef WSC_SERVER_SRC_CONFIG_PARAM_H_
#define WSC_SERVER_SRC_CONFIG_PARAM_H_

#include <atomic>
#include <concepts>
#include <string_view>
#include <vector>

#include "libwsc_server/value.h"
#include "src/config/json_pointer.h"

namespace wsc_server::config {

// An integer setting that applies while the server runs (D-48), declared once:
// its schema and default come from here.
class NumberParam {
 public:
  struct Spec {
    std::string_view path;  // "/<node>/<key>"
    int initial;
    int min;
    int max;
    std::string_view description;
  };

  // Adds itself to `all`.
  NumberParam(std::vector<NumberParam*>& all, const Spec& spec)
      : spec_(spec), number_(spec.initial) {
    all.push_back(this);
  }
  NumberParam(const NumberParam&) = delete;
  NumberParam& operator=(const NumberParam&) = delete;

  [[nodiscard]] const Spec& spec() const { return spec_; }
  // The path of its ConfigNode, and its key there.
  [[nodiscard]] std::string_view node() const {
    return spec_.path.substr(0, spec_.path.rfind('/'));
  }
  [[nodiscard]] std::string_view key() const {
    return spec_.path.substr(spec_.path.rfind('/') + 1);
  }
  [[nodiscard]] Json Schema() const {
    return {{"type", "integer"},
            {"minimum", spec_.min},
            {"maximum", spec_.max},
            {"description", spec_.description}};
  }
  // `number` has passed the schema.
  void Set(int number) { number_.store(number, std::memory_order_relaxed); }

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
  Param(std::vector<NumberParam*>& all, const Spec& spec)
    requires std::integral<T>
      : NumberParam(all, spec), unit_(1) {}
  Param(std::vector<NumberParam*>& all, T unit, const Spec& spec)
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

}  // namespace wsc_server::config

#endif  // WSC_SERVER_SRC_CONFIG_PARAM_H_

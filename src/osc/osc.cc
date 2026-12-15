#include "src/osc/osc.h"

#include <algorithm>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

namespace wsc_server::osc {
namespace {

// The bytes, a 0, and more 0s up to a multiple of 4.
void AppendString(std::string_view text, std::vector<uint8_t>& out) {
  out.insert(out.end(), text.begin(), text.end());
  out.resize(out.size() + 4 - text.size() % 4, 0);
}

template <std::unsigned_integral T>
void AppendBigEndian(T value, std::vector<uint8_t>& out) {
  for (size_t i = sizeof(T); i > 0; --i) {
    out.push_back(static_cast<uint8_t>(value >> (8 * (i - 1))));
  }
}

std::string_view TypeTags(const Argument& argument) {
  struct Tags {
    std::string_view operator()(int32_t) const { return ",i"; }
    std::string_view operator()(int64_t) const { return ",h"; }
    std::string_view operator()(float) const { return ",f"; }
    std::string_view operator()(double) const { return ",d"; }
    std::string_view operator()(bool value) const {
      return value ? ",T" : ",F";
    }
    std::string_view operator()(const std::string&) const { return ",s"; }
  };
  return std::visit(Tags{}, argument);
}

}  // namespace

bool IsAddressText(std::string_view text) {
  constexpr std::string_view kPatternCharacters = "#*,?[]{}";
  return std::ranges::all_of(text, [&](char c) {
    return c > ' ' && c <= '~' &&
           kPatternCharacters.find(c) == std::string_view::npos;
  });
}

void Encode(std::string_view address, const std::optional<Argument>& argument,
            std::vector<uint8_t>& out) {
  out.clear();
  AppendString(address, out);
  AppendString(argument ? TypeTags(*argument) : ",", out);
  if (!argument) return;
  std::visit(
      [&out](const auto& value) {
        using T = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<T, std::string>) {
          AppendString(value, out);
        } else if constexpr (sizeof(T) == 8) {
          AppendBigEndian(std::bit_cast<uint64_t>(value), out);
        } else if constexpr (sizeof(T) == 4) {
          AppendBigEndian(std::bit_cast<uint32_t>(value), out);
        }  // bool: the type tag says it all
      },
      *argument);
}

}  // namespace wsc_server::osc

#include "src/osc/osc.h"

#include <algorithm>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

#include "absl/functional/function_ref.h"
#include "libwsc/wire.h"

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

// Takes a string with its padding.
std::optional<std::string_view> TakeString(wsc::Reader& in) {
  const std::string_view rest = in.PeekText();
  const size_t size = rest.find('\0');
  if (size == std::string_view::npos) return std::nullopt;
  in.Bytes(size + 4 - size % 4);
  if (!in.ok()) return std::nullopt;
  return rest.substr(0, size);
}

// Takes the argument of type `tag`; nullopt for an unknown type.
std::optional<Value> TakeArgument(char tag, wsc::Reader& in) {
  switch (tag) {
    case 'i':
      return std::bit_cast<int32_t>(in.U32());
    case 'h':
      return std::bit_cast<int64_t>(in.U64());
    case 'f':
      return double{std::bit_cast<float>(in.U32())};
    case 'd':
      return std::bit_cast<double>(in.U64());
    case 's':
    case 'S':
      return TakeString(in);
    case 'T':
      return true;
    case 'F':
      return false;
    case 'N':
    case 'I':
      return std::monostate{};
    case 'b': {
      const size_t size = in.U32();
      in.Bytes(size);
      in.Bytes((4 - size % 4) % 4);
      return std::monostate{};
    }
    case 'c':  // a character, a colour, a MIDI message: 4 bytes
    case 'r':
    case 'm':
      return int64_t{in.U32()};
    case 't':
      in.U64();
      return std::monostate{};
    default:
      return std::nullopt;
  }
}

bool DecodeMessage(std::span<const uint8_t> bytes,
                   absl::FunctionRef<void(const Message&)> use) {
  wsc::Reader in(bytes);
  const std::optional<std::string_view> address = TakeString(in);
  if (!address || !address->starts_with('/')) return false;
  Message message{.address = *address, .arguments = {}};
  if (in.remaining() > 0) {  // old senders leave the types out
    const std::optional<std::string_view> tags = TakeString(in);
    if (!tags || !tags->starts_with(',')) return false;
    for (const char tag : tags->substr(1)) {
      const std::optional<Value> value = TakeArgument(tag, in);
      if (!value || !in.ok()) return false;
      message.arguments.push_back(*value);
    }
  }
  use(message);
  return true;
}

bool DecodeElement(std::span<const uint8_t> bytes, int depth,
                   absl::FunctionRef<void(const Message&)> use) {
  constexpr std::string_view kBundle("#bundle\0", 8);
  constexpr int kMaxDepth = 8;  // far more than anyone nests
  wsc::Reader in(bytes);
  if (!in.PeekText().starts_with(kBundle)) return DecodeMessage(bytes, use);
  if (depth == kMaxDepth) return false;
  in.Bytes(kBundle.size());
  in.U64();  // when to apply it
  while (in.ok() && in.remaining() > 0) {
    const std::span<const uint8_t> element = in.Bytes(in.U32());
    if (!in.ok() || !DecodeElement(element, depth + 1, use)) return false;
  }
  return in.ok();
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

bool Decode(std::span<const uint8_t> datagram,
            absl::FunctionRef<void(const Message&)> use) {
  return DecodeElement(datagram, 0, use);
}

}  // namespace wsc_server::osc

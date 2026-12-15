#include "src/outputs/osc/osc_map.h"

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_replace.h"
#include "absl/strings/strip.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "libwsc/wire.h"
#include "src/osc/osc.h"

namespace wsc_server {
namespace {

constexpr std::string_view kIndexField = "{index}";
constexpr std::string_view kActionField = "{action}";

absl::Status Invalid(std::string_view message) {
  return wsc::Error(wsc::ErrorCode::kValidationFailed, message);
}

absl::Status DoesNotFit() {
  return Invalid("the value does not fit the OSC argument type");
}

template <typename Int>
absl::StatusOr<osc::Argument> Rounded(double value) {
  const double rounded = std::round(value);
  // 2^31 or 2^63: the first value above the type's range, exact as a double.
  constexpr double kEnd =
      2.0 *
      static_cast<double>(Int{1} << (std::numeric_limits<Int>::digits - 1));
  if (!(rounded >= -kEnd && rounded < kEnd)) return DoesNotFit();  // or NaN
  return osc::Argument(static_cast<Int>(rounded));
}

absl::StatusOr<osc::Argument> FromInt(int64_t value,
                                      std::optional<OscType> type) {
  const bool fits = std::in_range<int32_t>(value);
  if (!type) {
    if (fits) return osc::Argument(static_cast<int32_t>(value));
    return osc::Argument(value);
  }
  if (*type == OscType::kInt64) return osc::Argument(value);
  if (*type == OscType::kInt32) {
    if (!fits) return DoesNotFit();
    return osc::Argument(static_cast<int32_t>(value));
  }
  return ToArgument(static_cast<double>(value), *type);
}

}  // namespace

std::string_view ActionName(wsc::CueAction action) {
  switch (action) {
    case wsc::CueAction::kLoad:
      return "load";
    case wsc::CueAction::kStart:
      return "start";
    case wsc::CueAction::kStop:
      return "stop";
    case wsc::CueAction::kPause:
      return "pause";
    case wsc::CueAction::kResume:
      return "resume";
    case wsc::CueAction::kRelease:
      return "release";
  }
  return {};
}

absl::Status CheckOscPath(std::string_view path, size_t index_count, bool cue) {
  std::string plain(path);
  const int indices = absl::StrReplaceAll({{kIndexField, "0"}}, &plain);
  const int actions = absl::StrReplaceAll({{kActionField, "start"}}, &plain);
  if (!plain.starts_with('/') || !osc::IsAddressText(plain)) {
    return absl::InvalidArgumentError(
        absl::StrCat("\"", path,
                     "\" is no OSC address: / first, then printable ASCII "
                     "without spaces and # * , ? [ ] { }, except {index} and "
                     "{action}"));
  }
  if (std::cmp_greater(indices, index_count)) {
    return absl::InvalidArgumentError(
        absl::StrCat("\"", path, "\" has ", indices, " {index}, the address ",
                     index_count, " INDEX"));
  }
  if (actions > 0 && !cue) {
    return absl::InvalidArgumentError(
        absl::StrCat("\"", path, "\" has {action}, which only cues have"));
  }
  return absl::OkStatus();
}

void AppendOscPath(std::string_view path,
                   const AddressPattern::Indices& indices,
                   std::string_view action, std::string& out) {
  size_t next = 0;
  while (!path.empty()) {
    const size_t literal = path.find('{');
    absl::StrAppend(&out, path.substr(0, literal));
    if (literal == std::string_view::npos) return;
    path.remove_prefix(literal);
    if (absl::ConsumePrefix(&path, kIndexField)) {
      absl::StrAppend(&out, indices[next++]);
    } else if (absl::ConsumePrefix(&path, kActionField)) {
      absl::StrAppend(&out, action);
    } else {
      return;  // CheckOscPath() does not allow it
    }
  }
}

absl::StatusOr<osc::Argument> ToArgument(double value, OscType type) {
  switch (type) {
    case OscType::kInt32:
      return Rounded<int32_t>(value);
    case OscType::kInt64:
      return Rounded<int64_t>(value);
    case OscType::kFloat32:
      if (std::isfinite(value) &&
          std::abs(value) > std::numeric_limits<float>::max()) {
        return DoesNotFit();
      }
      return osc::Argument(static_cast<float>(value));
    case OscType::kFloat64:
      return osc::Argument(value);
    case OscType::kBool:
      return osc::Argument(value != 0);
    case OscType::kString:
      break;
  }
  return Invalid("a number is no OSC string");
}

absl::StatusOr<osc::Argument> ToArgument(const wsc::ControlParam& param,
                                         std::optional<OscType> type) {
  wsc::Reader in(param.value);
  switch (param.type) {
    case wsc::ValueType::kU8:
      return FromInt(in.U8(), type);
    case wsc::ValueType::kU16:
      return FromInt(in.U16(), type);
    case wsc::ValueType::kU32:
      return FromInt(in.U32(), type);
    case wsc::ValueType::kU64: {
      const uint64_t value = in.U64();
      if (std::in_range<int64_t>(value)) {
        return FromInt(static_cast<int64_t>(value), type);
      }
      if (!type || *type == OscType::kInt64) return DoesNotFit();
      return ToArgument(static_cast<double>(value), *type);
    }
    case wsc::ValueType::kI8:
      return FromInt(std::bit_cast<int8_t>(in.U8()), type);
    case wsc::ValueType::kI16:
      return FromInt(std::bit_cast<int16_t>(in.U16()), type);
    case wsc::ValueType::kI32:
      return FromInt(std::bit_cast<int32_t>(in.U32()), type);
    case wsc::ValueType::kI64:
      return FromInt(std::bit_cast<int64_t>(in.U64()), type);
    case wsc::ValueType::kF32:
      return ToArgument(std::bit_cast<float>(in.U32()),
                        type.value_or(OscType::kFloat32));
    case wsc::ValueType::kF64:
      return ToArgument(std::bit_cast<double>(in.U64()),
                        type.value_or(OscType::kFloat32));
    case wsc::ValueType::kBool:
      return FromInt(in.U8() != 0 ? 1 : 0, type);
    case wsc::ValueType::kString: {
      if (type.value_or(OscType::kString) != OscType::kString) {
        return Invalid("a string is no OSC number");
      }
      std::string text(param.value.begin(), param.value.end());
      if (text.find('\0') != std::string::npos) {
        return Invalid("an OSC string cannot hold a 0 byte");
      }
      return osc::Argument(std::move(text));
    }
  }
  return Invalid("unknown value type");
}

}  // namespace wsc_server

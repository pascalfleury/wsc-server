#include "src/outputs/osc/osc_map.h"

#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "libwsc/error.h"
#include "libwsc/packet.h"
#include "libwsc/types.h"
#include "src/osc/osc.h"

namespace wsc_server {
namespace {

using wsc::ValueType;

absl::StatusOr<osc::Argument> Convert(
    ValueType type, const std::vector<uint8_t>& value,
    std::optional<OscType> to = std::nullopt) {
  return ToArgument({.address = {}, .type = type, .value = value}, to);
}

std::vector<uint8_t> BigEndian(uint64_t bits, int size) {
  std::vector<uint8_t> out;
  for (int i = size - 1; i >= 0; --i) {
    out.push_back(static_cast<uint8_t>(bits >> (8 * i)));
  }
  return out;
}

std::string Path(std::string_view path, const AddressPattern::Indices& indices,
                 std::string_view action = "") {
  std::string out;
  AppendOscPath(path, indices, action, out);
  return out;
}

TEST(OscMapTest, FillsInThePlaceholders) {
  EXPECT_EQ(Path("/eos/cue/{index}/fire", {42}), "/eos/cue/42/fire");
  EXPECT_EQ(Path("/{index}/{index}/{action}", {1, 700}, "stop"), "/1/700/stop");
  EXPECT_EQ(Path("/go", {42}), "/go");
}

TEST(OscMapTest, ChecksPaths) {
  EXPECT_TRUE(CheckOscPath("/eos/cue/{index}/{action}", 1, true).ok());
  EXPECT_TRUE(CheckOscPath("/go", 1, false).ok());
  EXPECT_FALSE(CheckOscPath("eos", 0, true).ok());  // no slash
  EXPECT_FALSE(CheckOscPath("", 0, true).ok());
  EXPECT_FALSE(CheckOscPath("/a/{index}", 0, true).ok());    // no INDEX
  EXPECT_FALSE(CheckOscPath("/a/{action}", 0, false).ok());  // not a cue
  EXPECT_FALSE(CheckOscPath("/a/{other}", 1, true).ok());
  EXPECT_FALSE(CheckOscPath("/a/*", 0, true).ok());
}

TEST(OscMapTest, TakesTheClosestTypeWithoutAConfiguredOne) {
  EXPECT_EQ(*Convert(ValueType::kU8, {200}), osc::Argument(int32_t{200}));
  EXPECT_EQ(*Convert(ValueType::kI8, {0xFE}), osc::Argument(int32_t{-2}));
  EXPECT_EQ(*Convert(ValueType::kU16, {1, 0}), osc::Argument(int32_t{256}));
  EXPECT_EQ(*Convert(ValueType::kI16, {0xFF, 0xFF}),
            osc::Argument(int32_t{-1}));
  EXPECT_EQ(*Convert(ValueType::kI32, BigEndian(0xFFFFFFFF, 4)),
            osc::Argument(int32_t{-1}));
  EXPECT_EQ(*Convert(ValueType::kU32, BigEndian(0xFFFFFFFF, 4)),
            osc::Argument(int64_t{0xFFFFFFFF}));  // not an int32
  EXPECT_EQ(*Convert(ValueType::kI64, BigEndian(~uint64_t{0}, 8)),
            osc::Argument(int32_t{-1}));
  EXPECT_EQ(*Convert(ValueType::kU64, BigEndian(5, 8)),
            osc::Argument(int32_t{5}));
  EXPECT_EQ(
      *Convert(ValueType::kF32, BigEndian(std::bit_cast<uint32_t>(0.5F), 4)),
      osc::Argument(0.5F));
  EXPECT_EQ(
      *Convert(ValueType::kF64, BigEndian(std::bit_cast<uint64_t>(0.5), 8)),
      osc::Argument(0.5F));
  EXPECT_EQ(*Convert(ValueType::kBool, {7}), osc::Argument(int32_t{1}));
  EXPECT_EQ(*Convert(ValueType::kString, {'g', 'o'}),
            osc::Argument(std::string("go")));
}

TEST(OscMapTest, ConvertsToTheConfiguredType) {
  EXPECT_EQ(*Convert(ValueType::kU8, {200}, OscType::kFloat32),
            osc::Argument(200.0F));
  EXPECT_EQ(*Convert(ValueType::kU8, {200}, OscType::kFloat64),
            osc::Argument(200.0));
  EXPECT_EQ(*Convert(ValueType::kU8, {200}, OscType::kInt64),
            osc::Argument(int64_t{200}));
  EXPECT_EQ(*Convert(ValueType::kU8, {200}, OscType::kBool),
            osc::Argument(true));
  EXPECT_EQ(*ToArgument(2.6, OscType::kInt32), osc::Argument(int32_t{3}));
  EXPECT_EQ(*ToArgument(-2147483648.0, OscType::kInt32),
            osc::Argument(std::numeric_limits<int32_t>::min()));
}

TEST(OscMapTest, RefusesValuesThatDoNotFit) {
  const auto code = [](const absl::StatusOr<osc::Argument>& result) {
    return wsc::GetErrorCode(result.status());
  };
  constexpr auto kRejected = wsc::ErrorCode::kValidationFailed;
  EXPECT_EQ(code(ToArgument(2147483648.0, OscType::kInt32)), kRejected);
  EXPECT_EQ(code(ToArgument(9223372036854775808.0, OscType::kInt64)),
            kRejected);
  EXPECT_EQ(code(ToArgument(std::nan(""), OscType::kInt32)), kRejected);
  EXPECT_EQ(code(ToArgument(1e300, OscType::kFloat32)), kRejected);
  EXPECT_EQ(code(ToArgument(1, OscType::kString)), kRejected);
  EXPECT_EQ(
      code(Convert(ValueType::kU32, BigEndian(0xFFFFFFFF, 4), OscType::kInt32)),
      kRejected);
  EXPECT_EQ(code(Convert(ValueType::kU64, BigEndian(~uint64_t{0}, 8))),
            kRejected);
  EXPECT_EQ(code(Convert(ValueType::kString, {'1'}, OscType::kInt32)),
            kRejected);
  EXPECT_EQ(code(Convert(ValueType::kString, {'a', 0, 'b'})), kRejected);
}

}  // namespace
}  // namespace wsc_server

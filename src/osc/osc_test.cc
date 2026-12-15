#include "src/osc/osc.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server::osc {
namespace {

using ::testing::ElementsAreArray;

std::vector<uint8_t> Encoded(std::string_view address,
                             const std::optional<Argument>& argument) {
  std::vector<uint8_t> out = {1, 2, 3};  // replaced
  Encode(address, argument, out);
  return out;
}

std::vector<uint8_t> Bytes(std::string_view text) {
  return {text.begin(), text.end()};
}

// The example of the OSC 1.0 specification.
TEST(OscTest, EncodesTheSpecificationsExample) {
  EXPECT_THAT(Encoded("/oscillator/4/frequency", 440.0F),
              ElementsAreArray(
                  Bytes({"/oscillator/4/frequency\0,f\0\0\x43\xdc\0\0", 32})));
}

TEST(OscTest, EncodesAMessageWithoutArguments) {
  // Four characters need four 0 bytes: a string always ends with one.
  EXPECT_THAT(Encoded("/abc", std::nullopt),
              ElementsAreArray(Bytes({"/abc\0\0\0\0,\0\0\0", 12})));
}

TEST(OscTest, EncodesEachArgumentType) {
  EXPECT_THAT(Encoded("/a", int32_t{-2}),
              ElementsAreArray(Bytes({"/a\0\0,i\0\0\xff\xff\xff\xfe", 12})));
  EXPECT_THAT(Encoded("/a", int64_t{0x0102030405060708}),
              ElementsAreArray(Bytes({"/a\0\0,h\0\0\1\2\3\4\5\6\7\x08", 16})));
  EXPECT_THAT(
      Encoded("/a", 1.0),
      ElementsAreArray(Bytes({"/a\0\0,d\0\0\x3f\xf0\0\0\0\0\0\0", 16})));
  EXPECT_THAT(Encoded("/a", true),
              ElementsAreArray(Bytes({"/a\0\0,T\0\0", 8})));
  EXPECT_THAT(Encoded("/a", false),
              ElementsAreArray(Bytes({"/a\0\0,F\0\0", 8})));
  EXPECT_THAT(Encoded("/a", std::string("go")),
              ElementsAreArray(Bytes({"/a\0\0,s\0\0go\0\0", 12})));
}

TEST(OscTest, RefusesPatternCharactersInAddresses) {
  EXPECT_TRUE(IsAddressText("/eos/cue/4.2/fire"));
  for (const std::string_view text :
       {"a b", "a*", "a?", "[a]", "{a}", "a#", "a,b", "a\n", "caf\xc3\xa9"}) {
    EXPECT_FALSE(IsAddressText(text)) << text;
  }
  EXPECT_FALSE(IsAddressText({"a\0b", 3}));
}

}  // namespace
}  // namespace wsc_server::osc

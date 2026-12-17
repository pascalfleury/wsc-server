#include "src/osc/osc.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server::osc {
namespace {

using ::testing::ElementsAre;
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

// What Decode() found, as text.
std::vector<std::string> Decoded(std::string_view datagram,
                                 bool* well_formed = nullptr) {
  std::vector<std::string> found;
  const std::vector<uint8_t> bytes = Bytes(datagram);
  const bool ok = Decode(bytes, [&found](const Message& message) {
    std::string text(message.address);
    for (const Value& value : message.arguments) {
      text += ' ';
      text += testing::PrintToString(value);
    }
    found.push_back(std::move(text));
  });
  if (well_formed != nullptr) *well_formed = ok;
  return found;
}

TEST(OscDecodeTest, ReadsWhatTheEncoderWrites) {
  const std::vector<std::pair<Argument, Value>> cases = {
      {int32_t{-5}, int64_t{-5}},
      {int64_t{1} << 40, int64_t{1} << 40},
      {0.5F, 0.5},
      {0.1, 0.1},
      {true, true},
      {false, false},
      {std::string("four"), std::string_view("four")}};
  for (const auto& [sent, expected] : cases) {
    int messages = 0;
    EXPECT_TRUE(Decode(Encoded("/a/b", sent), [&](const Message& message) {
      ++messages;
      EXPECT_EQ(message.address, "/a/b");
      EXPECT_EQ(message.arguments, std::vector<Value>{expected});
    }));
    EXPECT_EQ(messages, 1);
  }
}

TEST(OscDecodeTest, SkipsWhatItDoesNotUse) {
  // A blob of 5 bytes, a time tag and a nil, then a number.
  bool ok = false;
  Decoded({"/a\0\0,btNi\0\0\0\0\0\0\5abcde\0\0\0tttttttt\0\0\0\7", 36}, &ok);
  EXPECT_TRUE(ok);
  EXPECT_TRUE(Decode(Bytes({"/a\0\0", 4}), [](const Message& message) {
    EXPECT_TRUE(message.arguments.empty());
  }));
}

TEST(OscDecodeTest, ReadsNestedBundles) {
  const std::string time(8, '\1');
  const std::string bundle("#bundle\0", 8);
  const std::string a("\0\0\0\4/a\0\0", 8);
  const std::string b("\0\0\0\4/b\0\0", 8);
  const std::string inner = bundle + time + b;
  std::string outer = bundle + time + a;
  outer += std::string("\0\0\0", 3) + static_cast<char>(inner.size()) + inner;
  outer += a;
  EXPECT_THAT(Decoded(outer), ElementsAre("/a", "/b", "/a"));

  std::string deep("/a\0\0", 4);
  for (int i = 0; i < 9; ++i) {
    std::string size = {0, 0, 0, 0};
    size[2] = static_cast<char>(deep.size() >> 8);
    size[3] = static_cast<char>(deep.size() & 0xFF);
    deep.insert(0, size);
    deep.insert(0, time);
    deep.insert(0, bundle);
  }
  bool ok = true;
  EXPECT_TRUE(Decoded(deep, &ok).empty());
  EXPECT_FALSE(ok);
}

TEST(OscDecodeTest, RejectsMalformedDatagrams) {
  for (const std::string_view datagram : std::vector<std::string_view>{
           {},
           {"/abc", 4},                           // no end
           {"abc\0", 4},                          // no slash
           {"/a\0", 3},                           // no padding
           {"/a\0\0i\0\0\0", 8},                  // no comma
           {"/a\0\0,i\0\0\0\0", 10},              // a short number
           {"/a\0\0,b\0\0\xff\xff\xff\xff", 12},  // a huge blob
           {"/a\0\0,z\0\0", 8},                   // an unknown type
           {"#bundle\0", 8},                      // no time
           {"#bundle\0tttttttt\0\0\0\x9/a\0\0", 24}}) {
    bool ok = true;
    Decoded(datagram, &ok);
    EXPECT_FALSE(ok) << testing::PrintToString(std::string(datagram));
  }
}

}  // namespace
}  // namespace wsc_server::osc

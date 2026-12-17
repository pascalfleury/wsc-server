#include "src/rdm/rdm.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "rdm/message.h"

namespace wsc_server::rdm {
namespace {

using ::testing::ElementsAre;
using ::testing::ElementsAreArray;
using ::testing::Optional;

constexpr Uid kServer = {.manufacturer = 0x7FF0, .device = 0x01020304};
constexpr Uid kDevice = {.manufacturer = 0x6574, .device = 0x00000001};

TEST(RdmTest, UidsAsText) {
  EXPECT_EQ(ToString(kDevice), "6574:00000001");
  EXPECT_THAT(ParseUid("6574:00000001"), Optional(kDevice));
  EXPECT_THAT(ParseUid("7FF0:0102030A"),
              Optional(Uid{.manufacturer = 0x7FF0, .device = 0x0102030A}));
  for (const char* bad : {"", "6574", "6574:1", "657400000001", "0x74:00000001",
                          "6574:0000000g", "6574:000000011", "6574: 0000001"}) {
    EXPECT_FALSE(ParseUid(bad).has_value()) << bad;
  }
}

// DMX_START_ADDRESS (0x00F0) SET to 5, written out by hand from E1.20.
TEST(RdmTest, EncodesASet) {
  constexpr std::array<uint8_t, 2> kData = {0x00, 0x05};
  const absl::StatusOr<std::vector<uint8_t>> got =
      Encode({.source = kServer,
              .destination = kDevice,
              .transaction = 7,
              .sub_device = 0x0102,
              .set = true,
              .pid = 0x00F0,
              .data = kData});
  ASSERT_TRUE(got.ok()) << got.status();
  std::vector<uint8_t> expected = {0x01, 26,                            //
                                   0x65, 0x74, 0x00, 0x00, 0x00, 0x01,  //
                                   0x7F, 0xF0, 0x01, 0x02, 0x03, 0x04,  //
                                   7,    1,    0,    0x01, 0x02,        //
                                   0x30, 0x00, 0xF0, 2,    0x00, 0x05};
  unsigned sum = 0xCC;
  for (const uint8_t b : expected) sum += b;
  expected.push_back(static_cast<uint8_t>(sum >> 8));
  expected.push_back(static_cast<uint8_t>(sum & 0xFF));
  EXPECT_THAT(*got, ElementsAreArray(expected));

  const std::vector<uint8_t> too_long(kMaxData + 1);
  EXPECT_FALSE(Encode({.source = kServer,
                       .destination = kDevice,
                       .pid = 1,
                       .data = too_long})
                   .ok());
}

constexpr RdmCommandHeader kGet = {
    .source_uid = {.manu = 0x7FF0, .id = 0x01020304},
    .dest_uid = {.manu = 0x6574, .id = 1},
    .transaction_num = 9,
    .port_id = 1,
    .subdevice = 3,
    .command_class = kRdmCCGetCommand,
    .param_id = 0x0060};

// What ETC's responder side packed, without the start code.
std::vector<uint8_t> Bytes(const RdmBuffer& buffer) {
  const std::span<const uint8_t> all =
      std::span(buffer.data).first(buffer.data_len);
  return {all.begin() + 1, all.end()};
}

TEST(RdmTest, DecodesEachKindOfResponse) {
  constexpr std::array<uint8_t, 3> kData = {1, 2, 3};
  RdmBuffer buffer;
  ASSERT_EQ(rdm_pack_response(&kGet, 0, kData.data(), 3, &buffer),
            kEtcPalErrOk);
  const std::vector<uint8_t> ack = Bytes(buffer);
  const absl::StatusOr<Response> got = DecodeResponse(ack);
  ASSERT_TRUE(got.ok()) << got.status();
  EXPECT_EQ(got->source, kDevice);
  EXPECT_EQ(got->destination, kServer);
  EXPECT_EQ(got->transaction, 9);
  EXPECT_EQ(got->type, ResponseType::kAck);
  EXPECT_EQ(got->sub_device, 3);
  EXPECT_FALSE(got->set);
  EXPECT_EQ(got->pid, 0x0060);
  EXPECT_THAT(got->data, ElementsAre(1, 2, 3));

  ASSERT_EQ(rdm_pack_nack_response(&kGet, 0, kRdmNRUnknownPid, &buffer),
            kEtcPalErrOk);
  const std::vector<uint8_t> nack = Bytes(buffer);
  ASSERT_TRUE(DecodeResponse(nack).ok());
  EXPECT_EQ(DecodeResponse(nack)->type, ResponseType::kNack);
  EXPECT_THAT(DecodeResponse(nack)->data, ElementsAre(0, 0));

  ASSERT_EQ(rdm_pack_timer_response(&kGet, 0, 1500, &buffer), kEtcPalErrOk);
  const std::vector<uint8_t> timer = Bytes(buffer);
  ASSERT_TRUE(DecodeResponse(timer).ok());
  EXPECT_EQ(DecodeResponse(timer)->type, ResponseType::kAckTimer);
  EXPECT_THAT(DecodeResponse(timer)->data, ElementsAre(0, 15));

  ASSERT_EQ(rdm_pack_overflow_response(&kGet, kData.data(), 3, &buffer),
            kEtcPalErrOk);
  const std::vector<uint8_t> overflow = Bytes(buffer);
  ASSERT_TRUE(DecodeResponse(overflow).ok());
  EXPECT_EQ(DecodeResponse(overflow)->type, ResponseType::kAckOverflow);
}

// Puts a right checksum on a message without start code.
std::vector<uint8_t> WithChecksum(std::vector<uint8_t> message) {
  unsigned sum = 0xCC;
  for (size_t i = 0; i + 2 < message.size(); ++i) sum += message[i];
  message[message.size() - 2] = static_cast<uint8_t>(sum >> 8);
  message[message.size() - 1] = static_cast<uint8_t>(sum & 0xFF);
  return message;
}

TEST(RdmTest, RejectsMalformedResponses) {
  constexpr std::array<uint8_t, 2> kData = {1, 2};
  RdmBuffer buffer;
  ASSERT_EQ(rdm_pack_response(&kGet, 0, kData.data(), 2, &buffer),
            kEtcPalErrOk);
  const std::vector<uint8_t> good = Bytes(buffer);
  ASSERT_TRUE(DecodeResponse(good).ok());

  for (size_t size = 0; size < good.size(); ++size) {
    EXPECT_FALSE(DecodeResponse(std::span(good).first(size)).ok()) << size;
  }
  EXPECT_FALSE(DecodeResponse(std::vector<uint8_t>(300)).ok());
  std::vector<uint8_t> flipped = good;
  flipped[23] ^= 1;
  EXPECT_FALSE(DecodeResponse(flipped).ok()) << "checksum";

  // Data that claims to be longer than the message: ETC's library accepts
  // it and would let its caller read past the end.
  std::vector<uint8_t> claims = good;
  claims[22] = 0xFF;
  EXPECT_FALSE(DecodeResponse(WithChecksum(claims)).ok());

  std::vector<uint8_t> request = good;
  request[19] = 0x20;  // GET_COMMAND
  EXPECT_FALSE(DecodeResponse(WithChecksum(request)).ok());
  std::vector<uint8_t> nack = good;
  nack[15] = 0x07;  // no such response type
  EXPECT_FALSE(DecodeResponse(WithChecksum(nack)).ok());
}

}  // namespace
}  // namespace wsc_server::rdm

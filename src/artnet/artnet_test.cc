#include "src/artnet/artnet.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"

namespace wsc_server::artnet {
namespace {

using ::testing::ElementsAre;
using ::testing::ElementsAreArray;

constexpr std::array<uint8_t, 8> kId = {'A', 'r', 't', '-', 'N', 'e', 't', 0};

std::vector<uint8_t> Dmx(const DmxPacket& packet) {
  std::array<uint8_t, kMaxDmxPacketSize> out{};
  const absl::StatusOr<size_t> size = EncodeDmx(packet, out);
  EXPECT_TRUE(size.ok()) << size.status();
  return {out.begin(), out.begin() + size.value_or(0)};
}

TEST(ArtNetTest, EncodesArtDmxAtSpecOffsets) {
  const std::array<uint8_t, 4> slots = {1, 2, 3, 4};
  const std::vector<uint8_t> p =
      Dmx({.sequence = 7, .port_address = 0x1234, .slots = slots});
  EXPECT_THAT(p, ElementsAre('A', 'r', 't', '-', 'N', 'e', 't', 0,  //
                             0x00, 0x50,  // OpDmx, little-endian
                             0, 14,       // protocol version
                             7, 0,        // sequence, physical
                             0x34, 0x12,  // SubUni, Net
                             0, 4,        // length, big-endian
                             1, 2, 3, 4));
}

TEST(ArtNetTest, PadsToAnEvenLengthOfAtLeastTwo) {
  const std::array<uint8_t, 3> three = {9, 9, 9};
  const std::vector<uint8_t> odd = Dmx({.slots = three});
  EXPECT_THAT(std::span(odd).subspan(16), ElementsAre(0, 4, 9, 9, 9, 0));

  const std::vector<uint8_t> empty = Dmx({.slots = {}});
  EXPECT_THAT(std::span(empty).subspan(16), ElementsAre(0, 2, 0, 0));

  const std::vector<uint8_t> full(512, 0xAB);
  EXPECT_EQ(Dmx({.slots = full}).size(), kMaxDmxPacketSize);
}

TEST(ArtNetTest, RejectsWhatArtDmxCannotCarry) {
  std::array<uint8_t, kMaxDmxPacketSize + 2> out{};
  const std::vector<uint8_t> too_many(513);
  EXPECT_EQ(EncodeDmx({.slots = too_many}, out).status().code(),
            absl::StatusCode::kInvalidArgument);
  EXPECT_EQ(
      EncodeDmx({.port_address = 0x8000, .slots = {}}, out).status().code(),
      absl::StatusCode::kInvalidArgument);
  std::array<uint8_t, 10> small{};
  EXPECT_EQ(EncodeDmx({.slots = {}}, small).status().code(),
            absl::StatusCode::kResourceExhausted);
}

TEST(ArtNetTest, EncodesArtSync) {
  std::array<uint8_t, kSyncPacketSize> out{};
  ASSERT_EQ(EncodeSync(out).value(), kSyncPacketSize);
  EXPECT_THAT(out, ElementsAre('A', 'r', 't', '-', 'N', 'e', 't', 0, 0x00, 0x52,
                               0, 14, 0, 0));
}

TEST(ArtNetTest, EncodesArtTimeCodeAtSpecOffsets) {
  std::array<uint8_t, kTimecodeSize> out{};
  ASSERT_EQ(EncodeTimecode({.hours = 23,
                            .minutes = 59,
                            .seconds = 58,
                            .frames = 29,
                            .rate = Timecode::Rate::k30},
                           out)
                .value(),
            kTimecodeSize);
  EXPECT_THAT(out, ElementsAre('A', 'r', 't', '-', 'N', 'e', 't', 0,  //
                               0x00, 0x97,      // OpTimeCode, little-endian
                               0, 14,           // protocol version
                               0, 0,            // filler, stream id: master
                               29, 58, 59, 23,  // frames first
                               3));             // SMPTE, 30 fps
}

TEST(ArtNetTest, EncodesArtPollThatDecodesBack) {
  std::array<uint8_t, kPollSize> out{};
  ASSERT_EQ(EncodePoll(out).value(), kPollSize);
  EXPECT_THAT(out, ElementsAre('A', 'r', 't', '-', 'N', 'e', 't', 0,  //
                               0x00, 0x20, 0, 14,  // OpPoll, version
                               0, 0,               // Flags, DiagPriority
                               0, 0, 0, 0,         // target range
                               0x7F, 0xF0,         // ESTA, high byte first
                               0x00, 0xFF));       // OEM
  const absl::StatusOr<Received> got = Decode(out);
  ASSERT_TRUE(got.ok()) << got.status();
  ASSERT_TRUE(std::holds_alternative<Poll>(*got));
  EXPECT_EQ(std::get<Poll>(*got).flags, 0);
}

// Offsets from the Art-Net 4 ArtPollReply table.
TEST(ArtNetTest, EncodesArtPollReplyAtSpecOffsets) {
  std::array<uint8_t, kPollReplySize> p{};
  p.fill(0xEE);
  const std::string long_name(100, 'L');  // cut to 63 bytes
  ASSERT_EQ(EncodePollReply({.ip = {192, 168, 1, 20},
                             .short_name = "wsc-server",
                             .long_name = long_name,
                             .node_report = "#0001 [0001] ok"},
                            p)
                .value(),
            kPollReplySize);
  EXPECT_THAT(std::span(p).first(8), ElementsAreArray(kId));
  EXPECT_THAT(std::span(p).subspan(8, 2), ElementsAre(0x00, 0x21));
  EXPECT_THAT(std::span(p).subspan(10, 4), ElementsAre(192, 168, 1, 20));
  EXPECT_THAT(std::span(p).subspan(14, 2), ElementsAre(0x36, 0x19));  // 6454
  EXPECT_THAT(std::span(p).subspan(24, 2), ElementsAre(0xF0, 0x7F));  // ESTA
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(&p[26])), "wsc-server");
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(&p[44])),
            std::string(63, 'L'));
  EXPECT_EQ(p[107], 0);  // the long name's terminating null
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(&p[108])),
            "#0001 [0001] ok");
  EXPECT_THAT(std::span(p).subspan(172, 2), ElementsAre(0, 0));  // NumPorts
  EXPECT_EQ(p[200], 0x01);                                       // Style
  EXPECT_THAT(std::span(p).subspan(207, 4), ElementsAre(192, 168, 1, 20));
  EXPECT_EQ(p[211], 1);     // BindIndex
  EXPECT_EQ(p[212], 0x08);  // Status2: 15-bit Port-Address
  EXPECT_THAT(std::span(p).subspan(226, 2), ElementsAre(0, 44));
  EXPECT_THAT(std::span(p).subspan(228), ::testing::Each(0));
}

std::vector<uint8_t> PollBytes(uint8_t op_hi, uint8_t version) {
  std::vector<uint8_t> p(kId.begin(), kId.end());
  p.insert(p.end(), {0x00, op_hi, 0, version, 0x02, 0x10});
  return p;
}

TEST(ArtNetTest, DecodesArtPoll) {
  const absl::StatusOr<Received> got = Decode(PollBytes(0x20, 14));
  ASSERT_TRUE(got.ok()) << got.status();
  const Poll* poll = std::get_if<Poll>(&*got);
  ASSERT_NE(poll, nullptr);
  EXPECT_EQ(poll->flags, 0x02);
  EXPECT_EQ(poll->diag_priority, 0x10);

  // Art-Net 4 adds fields after DiagPriority; they are ignored.
  std::vector<uint8_t> longer = PollBytes(0x20, 14);
  longer.resize(22);
  EXPECT_TRUE(Decode(longer).ok());
}

// A node with output ports at Port-Addresses 0x0123 and 0x0125 and an input
// port at 0x0127, as a 239-byte reply.
std::vector<uint8_t> NodeReply() {
  std::vector<uint8_t> p(kPollReplySize, 0);
  std::ranges::copy(kId, p.begin());
  p[9] = 0x21;  // OpPollReply
  p[10] = 10;
  p[11] = 0;
  p[12] = 0;
  p[13] = 42;
  p[18] = 0x01;       // NetSwitch
  p[19] = 0x02;       // SubSwitch
  p[174] = 0x80;      // PortTypes: output,
  p[175] = 0x80;      // output,
  p[176] = 0x40;      // input,
  p[177] = 0x00;      // no port
  p[186 + 2] = 0x07;  // SwIn[2]
  p[190] = 0x03;      // SwOut[0]
  p[191] = 0x05;      // SwOut[1]
  p[190 + 3] = 0x09;  // SwOut[3], unused port: ignored
  p[211] = 2;         // BindIndex
  return p;
}

TEST(ArtNetTest, DecodesTheSubscriptionsOfAnArtPollReply) {
  const absl::StatusOr<Received> got = Decode(NodeReply());
  ASSERT_TRUE(got.ok()) << got.status();
  const Node* node = std::get_if<Node>(&*got);
  ASSERT_NE(node, nullptr);
  EXPECT_THAT(node->ip, ElementsAre(10, 0, 0, 42));
  EXPECT_EQ(node->bind_index, 2);
  EXPECT_THAT(node->port_addresses,
              ::testing::UnorderedElementsAre(0x0123, 0x0125, 0x0127));

  // Older nodes send 207 bytes, without BindIndex.
  std::vector<uint8_t> old = NodeReply();
  old.resize(kMinPollReplySize);
  const absl::StatusOr<Received> old_got = Decode(old);
  ASSERT_TRUE(old_got.ok()) << old_got.status();
  EXPECT_EQ(std::get<Node>(*old_got).bind_index, 0);
  old.pop_back();
  EXPECT_EQ(Decode(old).status().code(), absl::StatusCode::kInvalidArgument);
}

TEST(ArtNetTest, DecodesWhatANodeSaysAboutItself) {
  std::vector<uint8_t> reply = NodeReply();
  const auto put = [&reply](size_t at, std::string_view text) {
    std::ranges::copy(text, reply.begin() + static_cast<ptrdiff_t>(at));
  };
  put(16, {"\x01\x02", 2});              // VersInfo
  put(20, "\x12\x34");                   // Oem
  put(24, "te");                         // EstaMan, low byte first
  put(26, "eighteen bytes yes");         // ShortName without its null
  put(44, "Dimmer room");                // LongName
  put(201, "\x02\x03\x04\x05\x06\x07");  // MAC
  const absl::StatusOr<Received> got = Decode(reply);
  ASSERT_TRUE(got.ok()) << got.status();
  const Node& node = std::get<Node>(*got);
  EXPECT_EQ(node.short_name, "eighteen bytes yes");
  EXPECT_EQ(node.long_name, "Dimmer room");
  EXPECT_THAT(node.mac, ElementsAre(2, 3, 4, 5, 6, 7));
  EXPECT_EQ(node.firmware, 0x0102);
  EXPECT_EQ(node.oem, 0x1234);
  EXPECT_EQ(node.esta, 0x6574);
  EXPECT_FALSE(node.rdm);
  EXPECT_THAT(node.ports, ElementsAre(NodePort{.number = 1, .output = 0x0123},
                                      NodePort{.number = 2, .output = 0x0125},
                                      NodePort{.number = 3, .input = 0x0127}));
}

TEST(ArtNetTest, OnlyOutputPortsOfAnRdmNodeDoRdm) {
  std::vector<uint8_t> reply = NodeReply();
  const absl::StatusOr<Received> without = Decode(reply);
  ASSERT_TRUE(without.ok()) << without.status();
  EXPECT_THAT(std::get<Node>(*without).rdm_port_addresses,
              ::testing::IsEmpty());
  reply[23] = 0x02;  // Status1: RDM
  const absl::StatusOr<Received> with = Decode(reply);
  ASSERT_TRUE(with.ok()) << with.status();
  EXPECT_THAT(std::get<Node>(*with).rdm_port_addresses,
              ElementsAre(0x0123, 0x0125));
}

TEST(ArtNetTest, EncodesArtTodRequest) {
  std::array<uint8_t, kTodRequestSize> p{};
  p.fill(0xEE);
  ASSERT_EQ(EncodeTodRequest(0x1234, p).value_or(0), kTodRequestSize);
  EXPECT_THAT(std::span(p).first(8), ElementsAreArray(kId));
  EXPECT_THAT(std::span(p).subspan(8, 4), ElementsAre(0x00, 0x80, 0, 14));
  EXPECT_THAT(std::span(p).subspan(12, 9), ::testing::Each(0));
  EXPECT_THAT(std::span(p).subspan(21, 4), ElementsAre(0x12, 0, 1, 0x34));
  EXPECT_THAT(std::span(p).subspan(25), ::testing::Each(0));
  EXPECT_FALSE(EncodeTodRequest(0x8000, p).ok());
}

// An ArtTodData for Port-Address 0x0123, port 2, with two devices.
std::vector<uint8_t> TodBytes() {
  std::vector<uint8_t> p(kId.begin(), kId.end());
  p.insert(p.end(), {0x00, 0x81, 0, 14,   1,    2,    0,    0,    0, 0,
                     0,    0,    3, 0x01, 0x00, 0x23, 0x01, 0x02, 5, 2});
  p.insert(p.end(), {0x65, 0x74, 0, 0, 0, 1, 0x65, 0x74, 0, 0, 0, 2});
  return p;
}

TEST(ArtNetTest, DecodesArtTodData) {
  const absl::StatusOr<Received> got = Decode(TodBytes());
  ASSERT_TRUE(got.ok()) << got.status();
  const TodData* tod = std::get_if<TodData>(&*got);
  ASSERT_NE(tod, nullptr);
  EXPECT_EQ(tod->port, 2);
  EXPECT_EQ(tod->bind_index, 3);
  EXPECT_EQ(tod->port_address, 0x0123);
  EXPECT_TRUE(tod->available);
  EXPECT_EQ(tod->uid_total, 0x0102);
  EXPECT_EQ(tod->block_count, 5);
  ASSERT_EQ(tod->uids.size(), 2);
  EXPECT_THAT(tod->uids[1], ElementsAre(0x65, 0x74, 0, 0, 0, 2));

  // Every cut of the packet misses something.
  const std::vector<uint8_t> whole = TodBytes();
  for (size_t size = 0; size < whole.size(); ++size) {
    EXPECT_FALSE(Decode(std::span(whole).first(size)).ok()) << size;
  }
  std::vector<uint8_t> nak = TodBytes();
  nak[22] = 0xFF;
  const absl::StatusOr<Received> none = Decode(nak);
  ASSERT_TRUE(none.ok()) << none.status();
  EXPECT_FALSE(std::get<TodData>(*none).available);
  EXPECT_THAT(std::get<TodData>(*none).uids, ::testing::IsEmpty());
}

TEST(ArtNetTest, ArtRdmCarriesAnRdmMessage) {
  constexpr std::array<uint8_t, 4> kMessage = {0x01, 0x18, 0xAA, 0xBB};
  std::array<uint8_t, kMaxRdmPacketSize> p{};
  const absl::StatusOr<size_t> size =
      EncodeRdm({.port_address = 0x1234, .message = kMessage}, p);
  ASSERT_EQ(size.value_or(0), kRdmHeaderSize + kMessage.size());
  EXPECT_THAT(std::span(p).subspan(8, 5), ElementsAre(0x00, 0x83, 0, 14, 1));
  EXPECT_THAT(std::span(p).subspan(13, 8), ::testing::Each(0));
  EXPECT_THAT(std::span(p).subspan(21, 3), ElementsAre(0x12, 0, 0x34));
  EXPECT_THAT(std::span(p).subspan(24, 4), ElementsAreArray(kMessage));

  const absl::StatusOr<Received> got = Decode(std::span(p).first(*size));
  ASSERT_TRUE(got.ok()) << got.status();
  EXPECT_EQ(std::get<RdmPacket>(*got).port_address, 0x1234);
  EXPECT_THAT(std::get<RdmPacket>(*got).message, ElementsAreArray(kMessage));
  EXPECT_FALSE(Decode(std::span(p).first(kRdmHeaderSize - 1)).ok());
}

TEST(ArtNetTest, OurOwnArtPollReplySubscribesToNothing) {
  std::array<uint8_t, kPollReplySize> p{};
  ASSERT_TRUE(EncodePollReply({.ip = {10, 0, 0, 1},
                               .short_name = "s",
                               .long_name = "l",
                               .node_report = ""},
                              p)
                  .ok());
  const absl::StatusOr<Received> got = Decode(p);
  ASSERT_TRUE(got.ok()) << got.status();
  EXPECT_THAT(std::get<Node>(*got).port_addresses, ::testing::IsEmpty());
}

TEST(ArtNetTest, RejectsOtherPacketsAndOldOrBrokenPolls) {
  EXPECT_EQ(Decode(PollBytes(0x50, 14)).status().code(),
            absl::StatusCode::kUnimplemented);  // ArtDmx
  EXPECT_EQ(Decode(PollBytes(0x20, 13)).status().code(),
            absl::StatusCode::kInvalidArgument);  // protocol version 13
  std::vector<uint8_t> short_poll = PollBytes(0x20, 14);
  short_poll.pop_back();
  EXPECT_EQ(Decode(short_poll).status().code(),
            absl::StatusCode::kInvalidArgument);
  std::vector<uint8_t> not_artnet = PollBytes(0x20, 14);
  not_artnet[0] = 'B';
  EXPECT_EQ(Decode(not_artnet).status().code(),
            absl::StatusCode::kInvalidArgument);
  EXPECT_EQ(Decode({}).status().code(), absl::StatusCode::kInvalidArgument);
}

}  // namespace
}  // namespace wsc_server::artnet

#include "src/e131/e131.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "gmock/gmock.h"
#include "gtest/gtest.h"
#include "src/core/uuid.h"

namespace wsc_server::e131 {
namespace {

using ::testing::ElementsAre;
using ::testing::ElementsAreArray;

uint16_t U16At(std::span<const uint8_t> b, size_t offset) {
  return static_cast<uint16_t>((b[offset] << 8) | b[offset + 1]);
}

DataPacket Sample(std::span<const uint8_t> slots) {
  return {.cid = Uuid::Parse("35797cde-3def-48f8-bb5a-19713477591e").value(),
          .source_name = "wsc-server",
          .priority = 120,
          .sync_address = 7,
          .sequence = 42,
          .options = kOptionPreview,
          .universe = 0x0102,
          .slots = slots};
}

// Field offsets from ANSI E1.31-2018, table 4-1.
TEST(E131Test, EncodesAFullUniverseAtSpecOffsets) {
  std::vector<uint8_t> slots(512);
  for (size_t i = 0; i < slots.size(); ++i) slots[i] = static_cast<uint8_t>(i);
  std::array<uint8_t, kMaxPacketSize> out{};
  const DataPacket packet = Sample(slots);
  ASSERT_EQ(Encode(packet, out).value(), 638u);

  const std::span<const uint8_t> b = out;
  EXPECT_EQ(U16At(b, 0), 0x0010);
  EXPECT_EQ(U16At(b, 2), 0x0000);
  EXPECT_THAT(b.subspan(4, 12), ElementsAre('A', 'S', 'C', '-', 'E', '1', '.',
                                            '1', '7', 0, 0, 0));
  EXPECT_EQ(U16At(b, 16), 0x7000 | 622);  // root PDU length
  EXPECT_THAT(b.subspan(18, 4), ElementsAre(0, 0, 0, 4));
  EXPECT_THAT(b.subspan(22, 16), ElementsAreArray(packet.cid.bytes()));
  EXPECT_EQ(U16At(b, 38), 0x7000 | 600);  // framing PDU length
  EXPECT_THAT(b.subspan(40, 4), ElementsAre(0, 0, 0, 2));
  EXPECT_EQ(std::string(reinterpret_cast<const char*>(&b[44])), "wsc-server");
  EXPECT_EQ(b[107], 0);  // source name stays null-terminated
  EXPECT_EQ(b[108], 120);
  EXPECT_EQ(U16At(b, 109), 7);
  EXPECT_EQ(b[111], 42);
  EXPECT_EQ(b[112], kOptionPreview);
  EXPECT_EQ(U16At(b, 113), 0x0102);
  EXPECT_EQ(U16At(b, 115), 0x7000 | 523);  // DMP PDU length
  EXPECT_EQ(b[117], 0x02);
  EXPECT_EQ(b[118], 0xA1);
  EXPECT_EQ(U16At(b, 119), 0x0000);
  EXPECT_EQ(U16At(b, 121), 0x0001);
  EXPECT_EQ(U16At(b, 123), 513);
  EXPECT_EQ(b[125], 0x00);  // START code
  EXPECT_THAT(b.subspan(126), ElementsAreArray(slots));
}

TEST(E131Test, ShortUniverseShortensAllLengths) {
  const std::array<uint8_t, 3> slots = {1, 2, 3};
  std::array<uint8_t, kMaxPacketSize> out{};
  ASSERT_EQ(Encode(Sample(slots), out).value(), 129u);
  EXPECT_EQ(U16At(out, 16), 0x7000 | 113);
  EXPECT_EQ(U16At(out, 38), 0x7000 | 91);
  EXPECT_EQ(U16At(out, 115), 0x7000 | 14);
  EXPECT_EQ(U16At(out, 123), 4);
}

TEST(E131Test, RejectsOutOfRangeFields) {
  std::array<uint8_t, kMaxPacketSize> out{};
  const std::vector<uint8_t> too_many(513);
  DataPacket p = Sample({});
  p.universe = 0;
  EXPECT_FALSE(Encode(p, out).ok());
  p.universe = 64000;
  EXPECT_FALSE(Encode(p, out).ok());
  p = Sample({});
  p.priority = 201;
  EXPECT_FALSE(Encode(p, out).ok());
  p = Sample(too_many);
  EXPECT_FALSE(Encode(p, out).ok());
  const std::string long_name(64, 'x');
  p = Sample({});
  p.source_name = long_name;
  EXPECT_FALSE(Encode(p, out).ok());
  EXPECT_EQ(Encode(Sample({}), std::span(out).first(125)).status().code(),
            absl::StatusCode::kResourceExhausted);
}

TEST(E131Test, MulticastAddressFollowsUniverse) {
  EXPECT_THAT(MulticastAddress(1), ElementsAre(239, 255, 0, 1));
  EXPECT_THAT(MulticastAddress(0x1234), ElementsAre(239, 255, 0x12, 0x34));
}

TEST(E131DecodeTest, ReadsBackAnEncodedDataPacket) {
  const std::array<uint8_t, 3> slots = {1, 2, 3};
  std::array<uint8_t, kMaxPacketSize> out{};
  const DataPacket sent = Sample(slots);
  const size_t size = Encode(sent, out).value();

  const auto decoded = Decode(std::span(out).first(size));
  ASSERT_TRUE(decoded.ok()) << decoded.status();
  const auto& p = std::get<DataPacket>(*decoded);
  EXPECT_EQ(p.cid, sent.cid);
  EXPECT_EQ(p.source_name, "wsc-server");
  EXPECT_EQ(p.priority, 120);
  EXPECT_EQ(p.sync_address, 7);
  EXPECT_EQ(p.sequence, 42);
  EXPECT_EQ(p.options, kOptionPreview);
  EXPECT_EQ(p.universe, 0x0102);
  EXPECT_THAT(p.slots, ElementsAre(1, 2, 3));
}

// Section 4.2: root vector 0x08, framing vector 0x01, 49 bytes.
std::vector<uint8_t> SyncBytes(uint8_t framing_vector) {
  std::array<uint8_t, kSyncPacketSize> out{};
  const size_t size =
      EncodeSync({.cid = Sample({}).cid, .sequence = 9, .sync_address = 5}, out)
          .value();
  EXPECT_EQ(size, 49u);
  EXPECT_EQ(U16At(out, 16), 0x7000 | 33);
  EXPECT_THAT(std::span(out).subspan(18, 4), ElementsAre(0, 0, 0, 8));
  EXPECT_EQ(U16At(out, 38), 0x7000 | 11);
  EXPECT_THAT(std::span(out).subspan(40, 9),
              ElementsAre(0, 0, 0, 1, 9, 0, 5, 0, 0));
  out[43] = framing_vector;
  return {out.begin(), out.end()};
}

// A universe discovery packet, field by field from ANSI E1.31-2018, table 4-3
// and section 8; page 1 of pages 0 to 2.
std::vector<uint8_t> DiscoveryBytes(std::span<const uint16_t> universes) {
  std::vector<uint8_t> p = SyncBytes(0x02);
  p.resize(44);
  const size_t total = 120 + 2 * universes.size();
  const auto put16 = [&p](size_t value) {
    p.push_back(static_cast<uint8_t>(value >> 8));
    p.push_back(static_cast<uint8_t>(value));
  };
  p[16] = static_cast<uint8_t>(0x70 | ((total - 16) >> 8));
  p[17] = static_cast<uint8_t>(total - 16);
  p[38] = static_cast<uint8_t>(0x70 | ((total - 38) >> 8));
  p[39] = static_cast<uint8_t>(total - 38);
  const std::string_view name = "Desk";
  p.insert(p.end(), name.begin(), name.end());
  p.resize(112);  // the name's 64 bytes, 4 reserved
  put16(0x7000 | (total - 112));
  p.insert(p.end(), {0, 0, 0, 1, 1, 2});  // vector, page, last page
  for (const uint16_t universe : universes) put16(universe);
  return p;
}

TEST(E131DecodeTest, ReadsAUniverseDiscoveryPacket) {
  const std::vector<uint8_t> bytes =
      DiscoveryBytes(std::vector<uint16_t>{1, 0x0203});
  const auto decoded = Decode(bytes);
  ASSERT_TRUE(decoded.ok()) << decoded.status();
  const auto& page = std::get<DiscoveryPacket>(*decoded);
  EXPECT_EQ(page.cid, Sample({}).cid);
  EXPECT_EQ(page.source_name, "Desk");
  EXPECT_EQ(page.page, 1);
  EXPECT_EQ(page.last_page, 2);
  EXPECT_THAT(page.universes, ElementsAre(1, 0x0203));
  EXPECT_THAT(MulticastAddress(kDiscoveryUniverse),
              ElementsAre(239, 255, 250, 214));

  std::array<uint8_t, kMaxDiscoveryPacketSize> out{};
  const absl::StatusOr<size_t> size = EncodeDiscovery(page, out);
  ASSERT_TRUE(size.ok()) << size.status();
  EXPECT_THAT(std::span(out).first(*size), ElementsAreArray(bytes));

  EXPECT_TRUE(Decode(DiscoveryBytes(std::vector<uint16_t>(512, 1))).ok());
  EXPECT_FALSE(Decode(DiscoveryBytes(std::vector<uint16_t>(513, 1))).ok());
  EXPECT_TRUE(Decode(DiscoveryBytes({})).ok());
  for (size_t cut = 0; cut < bytes.size(); ++cut) {
    EXPECT_FALSE(Decode(std::span(bytes).first(cut)).ok()) << cut;
  }
}

TEST(E131DecodeTest, ReadsASynchronisationPacket) {
  const auto decoded = Decode(SyncBytes(0x01));
  ASSERT_TRUE(decoded.ok()) << decoded.status();
  const auto& sync = std::get<SyncPacket>(*decoded);
  EXPECT_EQ(sync.sequence, 9);
  EXPECT_EQ(sync.sync_address, 5);
}

TEST(E131DecodeTest, SkipsPacketsTheServerDoesNotUse) {
  EXPECT_TRUE(absl::IsInvalidArgument(Decode(SyncBytes(0x03)).status()));

  const std::array<uint8_t, 1> slots = {1};
  std::array<uint8_t, kMaxPacketSize> out{};
  const size_t size = Encode(Sample(slots), out).value();
  out[125] = 0xDD;  // per-channel priority
  EXPECT_TRUE(
      absl::IsUnimplemented(Decode(std::span(out).first(size)).status()));
}

TEST(E131DecodeTest, RejectsMalformedPackets) {
  const std::array<uint8_t, 4> slots = {1, 2, 3, 4};
  std::array<uint8_t, kMaxPacketSize> out{};
  const size_t size = Encode(Sample(slots), out).value();
  const std::span<const uint8_t> good = std::span(out).first(size);
  ASSERT_TRUE(Decode(good).ok());

  EXPECT_TRUE(absl::IsInvalidArgument(Decode(good.first(size - 1)).status()));
  EXPECT_TRUE(absl::IsInvalidArgument(Decode(good.first(20)).status()));
  for (const size_t offset :
       {0uz, 4uz, 17uz, 21uz, 39uz, 113uz, 116uz, 118uz, 124uz}) {
    std::array<uint8_t, kMaxPacketSize> bad = out;
    bad[offset] ^= 0xFF;
    EXPECT_TRUE(
        absl::IsInvalidArgument(Decode(std::span(bad).first(size)).status()))
        << "offset " << offset;
  }
  std::array<uint8_t, kMaxPacketSize> bad = out;
  bad[108] = 201;  // priority
  EXPECT_TRUE(
      absl::IsInvalidArgument(Decode(std::span(bad).first(size)).status()));
}

}  // namespace
}  // namespace wsc_server::e131

#include "src/e131/e131.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <variant>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc/wire.h"
#include "src/platform/ip_address.h"

namespace wsc_server::e131 {
namespace {

constexpr std::array<uint8_t, 12> kAcnPacketId = {
    0x41, 0x53, 0x43, 0x2D, 0x45, 0x31, 0x2E, 0x31, 0x37, 0x00, 0x00, 0x00};
constexpr uint32_t kVectorRootData = 0x00000004;
constexpr uint32_t kVectorRootExtended = 0x00000008;
constexpr uint32_t kVectorFramingData = 0x00000002;
constexpr uint32_t kVectorExtendedSync = 0x00000001;
constexpr uint32_t kVectorExtendedDiscovery = 0x00000002;
constexpr uint32_t kVectorUniverseList = 0x00000001;
constexpr uint8_t kVectorDmpSetProperty = 0x02;
constexpr uint8_t kDmpAddressAndDataType = 0xA1;
constexpr size_t kSourceNameSize = kMaxSourceNameSize + 1;  // field size

// Offsets of the three PDU flags-and-length fields; each PDU runs to the end.
constexpr size_t kRootPdu = 16;
constexpr size_t kFramingPdu = 38;
constexpr size_t kDmpPdu = 115;
constexpr size_t kUniverseListPdu = 112;

uint16_t FlagsAndLength(size_t total, size_t pdu_start) {
  return static_cast<uint16_t>(0x7000 | (total - pdu_start));
}

void WriteRootLayer(wsc::Writer& w, size_t total, uint32_t vector,
                    const Uuid& cid) {
  w.U16(0x0010);  // preamble size
  w.U16(0x0000);  // post-amble size
  w.Bytes(kAcnPacketId);
  w.U16(FlagsAndLength(total, kRootPdu));
  w.U32(vector);
  w.Bytes(cid.bytes());
}

absl::Status Malformed(std::string_view what) {
  return absl::InvalidArgumentError(absl::StrCat("E1.31: ", what));
}

// The text of a source name field, which a null ends.
std::string_view SourceName(std::span<const uint8_t> field) {
  const auto end = std::ranges::find(field, uint8_t{0});
  return {reinterpret_cast<const char*>(field.data()),
          static_cast<size_t>(end - field.begin())};
}

absl::StatusOr<Received> DecodeDiscovery(wsc::Reader& r, const Uuid& cid,
                                         size_t total) {
  const std::span<const uint8_t> name = r.Bytes(kSourceNameSize);
  r.U32();  // reserved
  const uint16_t list = r.U16();
  const uint32_t vector = r.U32();
  DiscoveryPacket p{.cid = cid,
                    .source_name = {},
                    .page = r.U8(),
                    .last_page = r.U8(),
                    .universes = {}};
  if (!r.ok() || list != FlagsAndLength(total, kUniverseListPdu) ||
      vector != kVectorUniverseList) {
    return Malformed("bad universe discovery packet");
  }
  const std::span<const uint8_t> universes = r.Rest();
  if (universes.size() % 2 != 0 ||
      universes.size() > 2 * kMaxUniversesPerPage) {
    return Malformed("bad list of universes");
  }
  p.source_name = SourceName(name);
  p.universes.reserve(universes.size() / 2);
  for (size_t i = 0; i < universes.size(); i += 2) {
    p.universes.push_back(
        static_cast<uint16_t>((universes[i] << 8) | universes[i + 1]));
  }
  return p;
}

// The packets of the extended root vector.
absl::StatusOr<Received> DecodeExtended(wsc::Reader& r, const Uuid& cid,
                                        size_t total) {
  const uint16_t framing = r.U16();
  const uint32_t vector = r.U32();
  if (!r.ok() || framing != FlagsAndLength(total, kFramingPdu)) {
    return Malformed("bad framing layer");
  }
  if (vector == kVectorExtendedDiscovery) return DecodeDiscovery(r, cid, total);
  if (vector != kVectorExtendedSync) {
    return Malformed(absl::StrCat("framing vector ", vector));
  }
  SyncPacket sync{.cid = cid, .sequence = r.U8(), .sync_address = r.U16()};
  r.U16();  // reserved
  if (!r.ok()) return Malformed("bad synchronisation packet");
  return sync;
}

absl::StatusOr<Received> DecodeData(wsc::Reader& r, const Uuid& cid,
                                    size_t total) {
  const uint16_t framing = r.U16();
  const uint32_t framing_vector = r.U32();
  const std::span<const uint8_t> name = r.Bytes(kSourceNameSize);
  DataPacket p{.cid = cid,
               .source_name = {},
               .priority = r.U8(),
               .sync_address = r.U16(),
               .sequence = r.U8(),
               .options = r.U8(),
               .universe = r.U16(),
               .slots = {}};
  const uint16_t dmp = r.U16();
  const uint8_t dmp_vector = r.U8();
  const uint8_t types = r.U8();
  const uint16_t first_address = r.U16();
  const uint16_t increment = r.U16();
  const uint16_t count = r.U16();
  const uint8_t start_code = r.U8();
  p.slots = r.Rest();
  if (!r.ok() || framing_vector != kVectorFramingData ||
      framing != FlagsAndLength(total, kFramingPdu) ||
      dmp != FlagsAndLength(total, kDmpPdu) ||
      dmp_vector != kVectorDmpSetProperty || types != kDmpAddressAndDataType ||
      first_address != 0 || increment != 1 || count != 1 + p.slots.size() ||
      p.slots.size() > kMaxSlots) {
    return Malformed("bad data packet layout");
  }
  if (p.universe < kMinUniverse || p.universe > kMaxUniverse ||
      p.priority > kMaxPriority) {
    return Malformed("universe or priority out of range");
  }
  if (start_code != 0x00) {
    return absl::UnimplementedError(
        absl::StrCat("E1.31: START code 0x", absl::Hex(start_code)));
  }
  p.source_name = SourceName(name);
  return p;
}

}  // namespace

absl::StatusOr<size_t> Encode(const DataPacket& p, std::span<uint8_t> out) {
  if (p.universe < kMinUniverse || p.universe > kMaxUniverse) {
    return absl::InvalidArgumentError(absl::StrCat("sACN universe ", p.universe,
                                                   " is not in ", kMinUniverse,
                                                   "-", kMaxUniverse));
  }
  if (p.priority > kMaxPriority) {
    return absl::InvalidArgumentError(absl::StrCat(
        "sACN priority ", p.priority, " is not in 0-", kMaxPriority));
  }
  if (p.slots.size() > kMaxSlots) {
    return absl::InvalidArgumentError(absl::StrCat(
        p.slots.size(), " DMX slots exceed the maximum of ", kMaxSlots));
  }
  if (p.source_name.size() > kMaxSourceNameSize) {
    return absl::InvalidArgumentError(
        absl::StrCat("sACN source name of ", p.source_name.size(),
                     " bytes exceeds ", kMaxSourceNameSize));
  }
  const size_t total = kHeaderSize + p.slots.size();
  if (out.size() < total) {
    return absl::ResourceExhaustedError(absl::StrCat(
        "output buffer of ", out.size(), " bytes is below ", total));
  }

  wsc::Writer w(out);
  WriteRootLayer(w, total, kVectorRootData, p.cid);
  // Framing layer.
  w.U16(FlagsAndLength(total, kFramingPdu));
  w.U32(kVectorFramingData);
  w.Bytes(p.source_name);
  for (size_t i = p.source_name.size(); i < kSourceNameSize; ++i) w.U8(0);
  w.U8(p.priority);
  w.U16(p.sync_address);
  w.U8(p.sequence);
  w.U8(p.options);
  w.U16(p.universe);
  // DMP layer.
  w.U16(FlagsAndLength(total, kDmpPdu));
  w.U8(kVectorDmpSetProperty);
  w.U8(0xA1);     // address type and data type
  w.U16(0x0000);  // first property address
  w.U16(0x0001);  // address increment
  w.U16(static_cast<uint16_t>(1 + p.slots.size()));  // property value count
  w.U8(0x00);                                        // DMX START code
  w.Bytes(p.slots);
  return w.written();
}

absl::StatusOr<size_t> EncodeSync(const SyncPacket& p, std::span<uint8_t> out) {
  if (out.size() < kSyncPacketSize) {
    return absl::ResourceExhaustedError(absl::StrCat(
        "output buffer of ", out.size(), " bytes is below ", kSyncPacketSize));
  }
  wsc::Writer w(out);
  WriteRootLayer(w, kSyncPacketSize, kVectorRootExtended, p.cid);
  w.U16(FlagsAndLength(kSyncPacketSize, kFramingPdu));
  w.U32(kVectorExtendedSync);
  w.U8(p.sequence);
  w.U16(p.sync_address);
  w.U16(0);  // reserved
  return w.written();
}

absl::StatusOr<size_t> EncodeDiscovery(const DiscoveryPacket& p,
                                       std::span<uint8_t> out) {
  if (p.universes.size() > kMaxUniversesPerPage ||
      p.source_name.size() > kMaxSourceNameSize) {
    return absl::InvalidArgumentError(
        "sACN: the page of universes or the source name is too long");
  }
  const size_t total = kDiscoveryHeaderSize + 2 * p.universes.size();
  if (out.size() < total) {
    return absl::ResourceExhaustedError(absl::StrCat(
        "output buffer of ", out.size(), " bytes is below ", total));
  }
  wsc::Writer w(out);
  WriteRootLayer(w, total, kVectorRootExtended, p.cid);
  w.U16(FlagsAndLength(total, kFramingPdu));
  w.U32(kVectorExtendedDiscovery);
  w.Bytes(p.source_name);
  for (size_t i = p.source_name.size(); i < kSourceNameSize; ++i) w.U8(0);
  w.U32(0);  // reserved
  w.U16(FlagsAndLength(total, kUniverseListPdu));
  w.U32(kVectorUniverseList);
  w.U8(p.page);
  w.U8(p.last_page);
  for (const uint16_t universe : p.universes) w.U16(universe);
  return w.written();
}

absl::StatusOr<Received> Decode(std::span<const uint8_t> datagram) {
  wsc::Reader r(datagram);
  const uint16_t preamble = r.U16();
  const uint16_t postamble = r.U16();
  const std::span<const uint8_t> packet_id = r.Bytes(kAcnPacketId.size());
  const uint16_t root = r.U16();
  const uint32_t vector = r.U32();
  const std::span<const uint8_t> cid_bytes = r.Bytes(16);
  if (!r.ok() || preamble != 0x0010 || postamble != 0 ||
      !std::ranges::equal(packet_id, kAcnPacketId) ||
      root != FlagsAndLength(datagram.size(), kRootPdu)) {
    return Malformed("not an ACN root layer");
  }
  std::array<uint8_t, 16> cid{};
  std::ranges::copy(cid_bytes, cid.begin());
  switch (vector) {
    case kVectorRootData:
      return DecodeData(r, Uuid::FromBytes(cid), datagram.size());
    case kVectorRootExtended:
      return DecodeExtended(r, Uuid::FromBytes(cid), datagram.size());
    default:
      return Malformed(absl::StrCat("root vector ", vector));
  }
}

Ipv4Address MulticastAddress(uint16_t universe) {
  return {239, 255, static_cast<uint8_t>(universe >> 8),
          static_cast<uint8_t>(universe)};
}

}  // namespace wsc_server::e131

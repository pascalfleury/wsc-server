#include "src/artnet/artnet.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"
#include "libwsc/wire.h"

namespace wsc_server::artnet {
namespace {

constexpr std::array<uint8_t, 8> kId = {'A', 'r', 't', '-', 'N', 'e', 't', 0};
constexpr uint16_t kOpPoll = 0x2000;
constexpr uint16_t kOpPollReply = 0x2100;
constexpr uint16_t kOpDmx = 0x5000;
constexpr uint16_t kOpSync = 0x5200;
constexpr uint16_t kOpTodRequest = 0x8000;
constexpr uint16_t kOpTodData = 0x8100;
constexpr uint16_t kOpRdm = 0x8300;
constexpr uint16_t kOpTimeCode = 0x9700;
constexpr uint16_t kProtocolVersion = 14;

// ArtPollReply fields (Art-Net 4).
constexpr uint16_t kFirmwareVersion = 1;
constexpr uint16_t kOemUnknown = 0x00FF;
constexpr uint16_t kEstaPrototype = 0x7FF0;  // ESTA's prototype range
constexpr uint8_t kStyleController = 0x01;
constexpr uint8_t kStatus2PortAddress15Bit = 0x08;
constexpr uint8_t kBindIndexRoot = 1;
constexpr uint16_t kRefreshRateHz = 44;
constexpr uint8_t kTodFull = 0;        // ArtTodRequest and ArtTodData Command
constexpr uint8_t kRdmVersion = 0x01;  // RDM as standardised (E1.20)
constexpr size_t kShortNameSize = 18;
constexpr size_t kLongNameSize = 64;
constexpr size_t kNodeReportSize = 64;

// Art-Net writes OpCodes, the ArtPollReply port and the ESTA code
// little-endian; everything else big-endian.
void WriteLe16(wsc::Writer& w, uint16_t v) {
  w.U8(static_cast<uint8_t>(v & 0xFF));
  w.U8(static_cast<uint8_t>(v >> 8));
}

void WriteHeader(wsc::Writer& w, uint16_t op_code) {
  w.Bytes(kId);
  WriteLe16(w, op_code);
}

// `text` in a null-terminated field of `size` bytes, cut to fit.
void WriteString(wsc::Writer& w, std::string_view text, size_t size) {
  text = text.substr(0, size - 1);
  w.Bytes(text);
  for (size_t i = text.size(); i < size; ++i) w.U8(0);
}

absl::StatusOr<size_t> Written(const wsc::Writer& w) {
  if (!w.ok()) return absl::ResourceExhaustedError("Art-Net: buffer too small");
  return w.written();
}

}  // namespace

absl::StatusOr<size_t> EncodeDmx(const DmxPacket& packet,
                                 std::span<uint8_t> out) {
  if (packet.slots.size() > kMaxSlots) {
    return absl::InvalidArgumentError(
        absl::StrCat("Art-Net: ", packet.slots.size(), " slots"));
  }
  if (packet.port_address > kMaxPortAddress) {
    return absl::InvalidArgumentError(
        absl::StrCat("Art-Net: Port-Address ", packet.port_address));
  }
  // Even, and at least 2.
  const size_t length = std::max<size_t>(2, (packet.slots.size() + 1) & ~1U);
  wsc::Writer w(out);
  WriteHeader(w, kOpDmx);
  w.U16(kProtocolVersion);
  w.U8(packet.sequence);
  w.U8(0);                                                 // Physical
  w.U8(static_cast<uint8_t>(packet.port_address & 0xFF));  // SubUni
  w.U8(static_cast<uint8_t>(packet.port_address >> 8));    // Net
  w.U16(static_cast<uint16_t>(length));
  w.Bytes(packet.slots);
  for (size_t i = packet.slots.size(); i < length; ++i) w.U8(0);
  return Written(w);
}

absl::StatusOr<size_t> EncodeSync(std::span<uint8_t> out) {
  wsc::Writer w(out);
  WriteHeader(w, kOpSync);
  w.U16(kProtocolVersion);
  w.U8(0);  // Aux1
  w.U8(0);  // Aux2
  return Written(w);
}

absl::StatusOr<size_t> EncodeTimecode(const Timecode& time,
                                      std::span<uint8_t> out) {
  wsc::Writer w(out);
  WriteHeader(w, kOpTimeCode);
  w.U16(kProtocolVersion);
  w.U8(0);  // Filler1
  w.U8(0);  // StreamId: the master
  w.U8(time.frames);
  w.U8(time.seconds);
  w.U8(time.minutes);
  w.U8(time.hours);
  w.U8(static_cast<uint8_t>(time.rate));
  return Written(w);
}

absl::StatusOr<size_t> EncodePoll(std::span<uint8_t> out) {
  wsc::Writer w(out);
  WriteHeader(w, kOpPoll);
  w.U16(kProtocolVersion);
  w.U8(0);   // Flags
  w.U8(0);   // DiagPriority
  w.U16(0);  // TargetPortAddressTop
  w.U16(0);  // TargetPortAddressBottom
  w.U16(kEstaPrototype);
  w.U16(kOemUnknown);
  return Written(w);
}

absl::StatusOr<size_t> EncodePollReply(const PollReply& reply,
                                       std::span<uint8_t> out) {
  wsc::Writer w(out);
  WriteHeader(w, kOpPollReply);
  w.Bytes(reply.ip);
  WriteLe16(w, kPort);
  w.U16(kFirmwareVersion);
  w.U8(0);  // NetSwitch
  w.U8(0);  // SubSwitch
  w.U16(kOemUnknown);
  w.U8(0);  // UbeaVersion
  w.U8(0);  // Status1
  WriteLe16(w, kEstaPrototype);
  WriteString(w, reply.short_name, kShortNameSize);
  WriteString(w, reply.long_name, kLongNameSize);
  WriteString(w, reply.node_report, kNodeReportSize);
  w.U16(0);                                 // NumPorts
  for (int i = 0; i < 4 * 5; ++i) w.U8(0);  // PortTypes .. SwOut
  w.U8(0);                                  // AcnPriority
  w.U8(0);                                  // SwMacro
  w.U8(0);                                  // SwRemote
  for (int i = 0; i < 3; ++i) w.U8(0);      // spare
  w.U8(kStyleController);
  for (int i = 0; i < 6; ++i) w.U8(0);  // MAC: not reported
  w.Bytes(reply.ip);                    // BindIp
  w.U8(kBindIndexRoot);
  w.U8(kStatus2PortAddress15Bit);
  for (int i = 0; i < 4; ++i) w.U8(0);  // GoodOutputB
  w.U8(0);                              // Status3
  for (int i = 0; i < 6; ++i) w.U8(0);  // DefaultRespUID
  w.U16(0);                             // User
  w.U16(kRefreshRateHz);
  while (w.ok() && w.written() < kPollReplySize) w.U8(0);  // filler
  return Written(w);
}

absl::StatusOr<size_t> EncodeTodRequest(uint16_t port_address,
                                        std::span<uint8_t> out) {
  if (port_address > kMaxPortAddress) {
    return absl::InvalidArgumentError(
        absl::StrCat("Art-Net: Port-Address ", port_address));
  }
  wsc::Writer w(out);
  WriteHeader(w, kOpTodRequest);
  w.U16(kProtocolVersion);
  for (int i = 0; i < 2 + 7; ++i) w.U8(0);          // filler, spare
  w.U8(static_cast<uint8_t>(port_address >> 8));    // Net
  w.U8(kTodFull);                                   // Command
  w.U8(1);                                          // AddCount
  w.U8(static_cast<uint8_t>(port_address & 0xFF));  // Address[0]
  while (w.ok() && w.written() < kTodRequestSize) w.U8(0);
  return Written(w);
}

absl::StatusOr<size_t> EncodeRdm(const RdmPacket& packet,
                                 std::span<uint8_t> out) {
  if (packet.message.size() > kMaxRdmSize ||
      packet.port_address > kMaxPortAddress) {
    return absl::InvalidArgumentError(
        absl::StrCat("Art-Net: RDM message of ", packet.message.size(),
                     " bytes to Port-Address ", packet.port_address));
  }
  wsc::Writer w(out);
  WriteHeader(w, kOpRdm);
  w.U16(kProtocolVersion);
  w.U8(kRdmVersion);
  for (int i = 0; i < 1 + 5 + 2; ++i) w.U8(0);           // filler, spare, FIFO
  w.U8(static_cast<uint8_t>(packet.port_address >> 8));  // Net
  w.U8(0);                                               // Command: process
  w.U8(static_cast<uint8_t>(packet.port_address & 0xFF));
  w.Bytes(packet.message);
  return Written(w);
}

namespace {

absl::StatusOr<Received> DecodePoll(wsc::Reader& r) {
  const uint16_t version = r.U16();
  const Poll poll{.flags = r.U8(), .diag_priority = r.U8()};
  if (!r.ok() || version < kProtocolVersion) {
    return absl::InvalidArgumentError("Art-Net: bad ArtPoll");
  }
  return poll;
}

// ArtPollReply offsets (Art-Net 4 field table).
constexpr size_t kFirmwareAt = 16;
constexpr size_t kNetSwitchAt = 18;
constexpr size_t kSubSwitchAt = 19;
constexpr size_t kOemAt = 20;
constexpr size_t kStatus1At = 23;
constexpr uint8_t kStatus1Rdm = 0x02;
constexpr size_t kEstaAt = 24;  // low byte first
constexpr size_t kShortNameAt = 26;
constexpr size_t kLongNameAt = 44;
constexpr size_t kPortTypesAt = 174;
constexpr size_t kSwInAt = 186;
constexpr size_t kSwOutAt = 190;
constexpr size_t kMacAt = 201;
constexpr size_t kBindIndexAt = 211;
constexpr size_t kPorts = 4;
constexpr uint8_t kPortOutputs = 0x80;
constexpr uint8_t kPortInputs = 0x40;

// The text of a field that a null ends, unless it fills the field.
std::string Text(std::span<const uint8_t> field) {
  const auto end = std::ranges::find(field, uint8_t{0});
  return {field.begin(), end};
}

absl::StatusOr<Received> DecodePollReply(std::span<const uint8_t> d) {
  if (d.size() < kMinPollReplySize) {
    return absl::InvalidArgumentError("Art-Net: short ArtPollReply");
  }
  Node node{
      .ip = {d[10], d[11], d[12], d[13]},
      .bind_index = d.size() > kBindIndexAt ? d[kBindIndexAt] : uint8_t{0},
      .port_addresses = {},
      .short_name = Text(d.subspan(kShortNameAt, kShortNameSize)),
      .long_name = Text(d.subspan(kLongNameAt, kLongNameSize)),
      .firmware =
          static_cast<uint16_t>((d[kFirmwareAt] << 8) | d[kFirmwareAt + 1]),
      .oem = static_cast<uint16_t>((d[kOemAt] << 8) | d[kOemAt + 1]),
      .esta = static_cast<uint16_t>(d[kEstaAt] | (d[kEstaAt + 1] << 8)),
      .rdm = (d[kStatus1At] & kStatus1Rdm) != 0};
  std::ranges::copy(d.subspan(kMacAt, node.mac.size()), node.mac.begin());
  const auto net_sub = static_cast<uint16_t>(((d[kNetSwitchAt] & 0x7F) << 8) |
                                             ((d[kSubSwitchAt] & 0x0F) << 4));
  for (size_t port = 0; port < kPorts; ++port) {
    const uint8_t type = d[kPortTypesAt + port];
    NodePort entry{.number = static_cast<uint8_t>(port + 1)};
    if ((type & kPortInputs) != 0) {
      entry.input = net_sub | (d[kSwInAt + port] & 0x0F);
      node.port_addresses.push_back(*entry.input);
    }
    if ((type & kPortOutputs) != 0) {
      const auto output =
          static_cast<uint16_t>(net_sub | (d[kSwOutAt + port] & 0x0F));
      node.port_addresses.push_back(output);
      if (node.rdm) node.rdm_port_addresses.push_back(output);
      entry.output = output;
    }
    if (entry.input || entry.output) node.ports.push_back(entry);
  }
  return node;
}

// The fields that ArtTodData and ArtRdm share, after the OpCode.
bool SkipRdmVersion(wsc::Reader& r) {
  const uint16_t version = r.U16();
  r.U8();  // RdmVer: old nodes send 0
  return r.ok() && version >= kProtocolVersion;
}

uint16_t PortAddress(uint8_t net, uint8_t address) {
  return static_cast<uint16_t>(((net & 0x7F) << 8) | address);
}

absl::StatusOr<Received> DecodeTodData(wsc::Reader& r) {
  const bool version_ok = SkipRdmVersion(r);
  TodData tod;
  tod.port = r.U8();
  r.Bytes(6);  // spare
  tod.bind_index = r.U8();
  const uint8_t net = r.U8();
  tod.available = r.U8() == kTodFull;
  tod.port_address = PortAddress(net, r.U8());
  const uint16_t uid_total = r.U16();
  const uint8_t block_count = r.U8();
  const uint8_t uid_count = r.U8();
  if (tod.available) {
    tod.uid_total = uid_total;
    tod.block_count = block_count;
    for (int i = 0; i < uid_count && r.ok(); ++i) {
      const std::span<const uint8_t> uid = r.Bytes(6);
      if (r.ok()) std::ranges::copy(uid, tod.uids.emplace_back().begin());
    }
  }
  if (!r.ok() || !version_ok) {
    return absl::InvalidArgumentError("Art-Net: bad ArtTodData");
  }
  return tod;
}

absl::StatusOr<Received> DecodeRdm(wsc::Reader& r) {
  const bool version_ok = SkipRdmVersion(r);
  r.Bytes(1 + 5 + 2);  // filler, spare, FIFO
  const uint8_t net = r.U8();
  const uint8_t command = r.U8();
  const uint8_t address = r.U8();
  const RdmPacket packet{.port_address = PortAddress(net, address),
                         .message = r.Rest()};
  if (!r.ok() || !version_ok || command != 0) {
    return absl::InvalidArgumentError("Art-Net: bad ArtRdm");
  }
  return packet;
}

}  // namespace

absl::StatusOr<Received> Decode(std::span<const uint8_t> datagram) {
  wsc::Reader r(datagram);
  const std::span<const uint8_t> id = r.Bytes(kId.size());
  const uint8_t op_lo = r.U8();
  const uint8_t op_hi = r.U8();
  if (!r.ok() || !std::ranges::equal(id, kId)) {
    return absl::InvalidArgumentError("Art-Net: not an Art-Net packet");
  }
  const auto op_code = static_cast<uint16_t>(op_lo | (op_hi << 8));
  if (op_code == kOpPoll) return DecodePoll(r);
  if (op_code == kOpPollReply) return DecodePollReply(datagram);
  if (op_code == kOpTodData) return DecodeTodData(r);
  if (op_code == kOpRdm) return DecodeRdm(r);
  return absl::UnimplementedError(
      absl::StrCat("Art-Net: OpCode 0x", absl::Hex(op_code)));
}

}  // namespace wsc_server::artnet

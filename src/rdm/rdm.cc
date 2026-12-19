#include "src/rdm/rdm.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/ascii.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "rdm/message.h"

namespace wsc_server::rdm {
namespace {

constexpr uint8_t kPortId = 1;
constexpr Uid kAllDevices = {.manufacturer = 0xFFFF, .device = 0xFFFFFFFF};

RdmUid ToEtc(const Uid& uid) {
  return {.manu = uid.manufacturer, .id = uid.device};
}

Uid FromEtc(const RdmUid& uid) {
  return {.manufacturer = uid.manu, .device = uid.id};
}

absl::Status Bad(std::string_view what) {
  return absl::InvalidArgumentError(absl::StrCat("RDM: ", what));
}

// `request.data` has at most kMaxData bytes; `request.set` is not read.
absl::StatusOr<std::vector<uint8_t>> Pack(const Request& request,
                                          rdm_command_class_t command_class) {
  const RdmCommandHeader header = {.source_uid = ToEtc(request.source),
                                   .dest_uid = ToEtc(request.destination),
                                   .transaction_num = request.transaction,
                                   .port_id = kPortId,
                                   .subdevice = request.sub_device,
                                   .command_class = command_class,
                                   .param_id = request.pid};
  RdmBuffer buffer;
  if (rdm_pack_command(&header, request.data.data(),
                       static_cast<uint8_t>(request.data.size()),
                       &buffer) != kEtcPalErrOk) {
    return Bad("invalid request");
  }
  const std::span<const uint8_t> packed =
      std::span(buffer.data).first(buffer.data_len).subspan(1);
  return std::vector<uint8_t>(packed.begin(), packed.end());
}

// An answer of any command class.
struct Unpacked {
  rdm_command_class_t command_class;
  Response response;
};

absl::StatusOr<Unpacked> Unpack(std::span<const uint8_t> message) {
  RdmBuffer buffer = {};
  if (message.size() >= std::size(buffer.data)) return Bad("too long");
  buffer.data[RDM_OFFSET_STARTCODE] = E120_SC_RDM;
  std::ranges::copy(message, std::begin(buffer.data) + 1);
  buffer.data_len = message.size() + 1;

  RdmResponseHeader header;
  const uint8_t* data = nullptr;
  uint8_t data_len = 0;
  // The library checks the checksum and the message's length, but not that
  // the data has the length it claims.
  if (rdm_unpack_response(&buffer, &header, &data, &data_len) != kEtcPalErrOk ||
      !rdm_response_header_is_valid(&header) ||
      buffer.data_len != RDM_PACKED_SIZE(data_len) ||
      buffer.data[RDM_OFFSET_LENGTH] != RDM_HEADER_SIZE + data_len) {
    return Bad("malformed response");
  }
  return Unpacked{
      .command_class = header.command_class,
      .response = {
          .source = FromEtc(header.source_uid),
          .destination = FromEtc(header.dest_uid),
          .transaction = header.transaction_num,
          .type = static_cast<ResponseType>(header.resp_type),
          .message_count = header.msg_count,
          .sub_device = header.subdevice,
          .set = header.command_class == kRdmCCSetCommandResponse,
          .pid = header.param_id,
          .data = message.subspan(RDM_OFFSET_PARAM_DATA - 1, data_len)}};
}

}  // namespace

Uid UidFromBytes(const std::array<uint8_t, 6>& bytes) {
  Uid uid;
  uid.manufacturer = static_cast<uint16_t>((bytes[0] << 8) | bytes[1]);
  for (const uint8_t b : std::span(bytes).subspan(2)) {
    uid.device = (uid.device << 8) | b;
  }
  return uid;
}

std::string ToString(const Uid& uid) {
  return std::format("{:04x}:{:08x}", uid.manufacturer, uid.device);
}

std::optional<Uid> ParseUid(std::string_view text) {
  constexpr size_t kColon = 4;
  if (text.size() != 13 || text[kColon] != ':') return std::nullopt;
  const std::string_view manufacturer = text.substr(0, kColon);
  const std::string_view device = text.substr(kColon + 1);
  uint32_t manufacturer_id = 0;
  uint32_t device_id = 0;
  if (!std::ranges::all_of(manufacturer, absl::ascii_isxdigit) ||
      !std::ranges::all_of(device, absl::ascii_isxdigit) ||
      !absl::SimpleHexAtoi(manufacturer, &manufacturer_id) ||
      !absl::SimpleHexAtoi(device, &device_id)) {
    return std::nullopt;
  }
  return Uid{.manufacturer = static_cast<uint16_t>(manufacturer_id),
             .device = device_id};
}

absl::StatusOr<std::vector<uint8_t>> Encode(const Request& request) {
  if (request.data.size() > kMaxData) {
    return absl::InvalidArgumentError(absl::StrCat("RDM: ", request.data.size(),
                                                   " bytes of data, at most ",
                                                   kMaxData, " fit"));
  }
  return Pack(request, request.set ? kRdmCCSetCommand : kRdmCCGetCommand);
}

absl::StatusOr<Response> DecodeResponse(std::span<const uint8_t> message) {
  const absl::StatusOr<Unpacked> unpacked = Unpack(message);
  if (!unpacked.ok()) return unpacked.status();
  if (unpacked->command_class != kRdmCCGetCommandResponse &&
      unpacked->command_class != kRdmCCSetCommandResponse) {
    return Bad("no answer to a GET or SET");
  }
  const Response& response = unpacked->response;
  if ((response.type == ResponseType::kAckTimer ||
       response.type == ResponseType::kNack) &&
      response.data.size() != 2) {
    return Bad("ACK_TIMER or NACK_REASON without its two bytes");
  }
  return response;
}

std::vector<uint8_t> EncodeBranch(const Uid& source, const Uid& lower,
                                  const Uid& upper, uint8_t transaction) {
  std::vector<uint8_t> range;
  for (const Uid& uid : {lower, upper}) {
    for (int shift = 40; shift >= 0; shift -= 8) {
      range.push_back(static_cast<uint8_t>(ToNumber(uid) >> shift));
    }
  }
  return Pack({.source = source,
               .destination = kAllDevices,
               .transaction = transaction,
               .pid = E120_DISC_UNIQUE_BRANCH,
               .data = range},
              kRdmCCDiscoveryCommand)
      .value();
}

std::vector<uint8_t> EncodeMute(const Uid& source, const Uid& device,
                                uint8_t transaction) {
  return Pack({.source = source,
               .destination = device,
               .transaction = transaction,
               .pid = E120_DISC_MUTE,
               .data = {}},
              kRdmCCDiscoveryCommand)
      .value();
}

std::vector<uint8_t> EncodeUnmuteAll(const Uid& source, uint8_t transaction) {
  return Pack({.source = source,
               .destination = kAllDevices,
               .transaction = transaction,
               .pid = E120_DISC_UN_MUTE,
               .data = {}},
              kRdmCCDiscoveryCommand)
      .value();
}

std::optional<Uid> DecodeBranchAnswer(std::span<const uint8_t> bytes) {
  constexpr uint8_t kPreamble = 0xFE;
  constexpr size_t kMaxPreamble = 7;
  // The separator, the UID and the checksum, each byte of these sent as two.
  constexpr size_t kRest = 17;
  const size_t preamble = static_cast<size_t>(
      std::ranges::find_if(bytes, [](uint8_t b) { return b != kPreamble; }) -
      bytes.begin());
  RdmBuffer buffer = {};
  // The library does not check that all the bytes it reads were received.
  if (preamble > kMaxPreamble || bytes.size() < preamble + kRest ||
      bytes.size() > std::size(buffer.data)) {
    return std::nullopt;
  }
  std::ranges::copy(bytes, std::begin(buffer.data));
  buffer.data_len = bytes.size();
  RdmUid uid;
  if (rdm_unpack_dub_response(&buffer, &uid) != kEtcPalErrOk) {
    return std::nullopt;
  }
  return FromEtc(uid);
}

bool IsMuteAnswer(std::span<const uint8_t> message, const Uid& source,
                  const Uid& device) {
  const absl::StatusOr<Unpacked> unpacked = Unpack(message);
  return unpacked.ok() &&
         unpacked->command_class == kRdmCCDiscoveryCommandResponse &&
         unpacked->response.pid == E120_DISC_MUTE &&
         unpacked->response.source == device &&
         unpacked->response.destination == source;
}

}  // namespace wsc_server::rdm

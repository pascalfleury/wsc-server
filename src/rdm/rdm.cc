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

RdmUid ToEtc(const Uid& uid) {
  return {.manu = uid.manufacturer, .id = uid.device};
}

Uid FromEtc(const RdmUid& uid) {
  return {.manufacturer = uid.manu, .device = uid.id};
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
  const RdmCommandHeader header = {
      .source_uid = ToEtc(request.source),
      .dest_uid = ToEtc(request.destination),
      .transaction_num = request.transaction,
      .port_id = kPortId,
      .subdevice = request.sub_device,
      .command_class = request.set ? kRdmCCSetCommand : kRdmCCGetCommand,
      .param_id = request.pid};
  RdmBuffer buffer;
  if (rdm_pack_command(&header, request.data.data(),
                       static_cast<uint8_t>(request.data.size()),
                       &buffer) != kEtcPalErrOk) {
    return absl::InvalidArgumentError("RDM: invalid request");
  }
  const std::span<const uint8_t> packed =
      std::span(buffer.data).first(buffer.data_len).subspan(1);
  return std::vector<uint8_t>(packed.begin(), packed.end());
}

absl::StatusOr<Response> DecodeResponse(std::span<const uint8_t> message) {
  const auto bad = [](std::string_view what) {
    return absl::InvalidArgumentError(absl::StrCat("RDM: ", what));
  };
  RdmBuffer buffer = {};
  if (message.size() >= std::size(buffer.data)) return bad("too long");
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
    return bad("malformed response");
  }
  if (header.command_class != kRdmCCGetCommandResponse &&
      header.command_class != kRdmCCSetCommandResponse) {
    return bad("no answer to a GET or SET");
  }
  const Response response = {
      .source = FromEtc(header.source_uid),
      .destination = FromEtc(header.dest_uid),
      .transaction = header.transaction_num,
      .type = static_cast<ResponseType>(header.resp_type),
      .sub_device = header.subdevice,
      .set = header.command_class == kRdmCCSetCommandResponse,
      .pid = header.param_id,
      .data = message.subspan(RDM_OFFSET_PARAM_DATA - 1, data_len)};
  if ((response.type == ResponseType::kAckTimer ||
       response.type == ResponseType::kNack) &&
      data_len != 2) {
    return bad("ACK_TIMER or NACK_REASON without its two bytes");
  }
  return response;
}

}  // namespace wsc_server::rdm

#include "src/outputs/rdm/rdm_query.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/ascii.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "libwsc/error.h"
#include "libwsc/types.h"

namespace wsc_server {
namespace {

using config::Json;

// What fits in the data of a STATE_ANSWER (CODEC.org).
constexpr size_t kMaxAnswer = 65527;

absl::Status Invalid(std::string_view message) {
  return wsc::Error(wsc::ErrorCode::kValidationFailed, message);
}

std::optional<uint16_t> ParseHex16(std::string_view text) {
  uint32_t value = 0;
  if (text.empty() || text.size() > 4 ||
      !std::ranges::all_of(text, absl::ascii_isxdigit) ||
      !absl::SimpleHexAtoi(text, &value)) {
    return std::nullopt;
  }
  return static_cast<uint16_t>(value);
}

// "<uid>/<pid>[/<sub_device>]" into `query`.
absl::Status ParseTarget(std::string_view target, RdmQuery& query) {
  const std::vector<std::string_view> parts = absl::StrSplit(target, '/');
  const std::optional<rdm::Uid> uid = rdm::ParseUid(parts[0]);
  const std::optional<uint16_t> pid =
      parts.size() > 1 ? ParseHex16(parts[1]) : std::nullopt;
  const std::optional<uint16_t> sub_device =
      parts.size() > 2 ? ParseHex16(parts[2]) : uint16_t{0};
  if (!uid || !pid || !sub_device || parts.size() > 3) {
    return Invalid(
        "an RDM target is <uid>/<pid>[/<sub_device>] in hex, such as "
        "6574:00000001/0060");
  }
  if (rdm::IsBroadcast(*uid)) {
    return Invalid("RDM requests to many devices at once are not supported");
  }
  if (*pid == 0 || *pid == rdm::kPidQueuedMessage) {
    return Invalid("the server does not pass on this RDM parameter");
  }
  query.uid = *uid;
  query.pid = *pid;
  query.sub_device = *sub_device;
  return absl::OkStatus();
}

}  // namespace

absl::StatusOr<RdmQuery> ParseRdmQuery(const wsc::Packet& packet) {
  const auto* state_query = std::get_if<wsc::StateQuery>(&packet.body);
  if (state_query == nullptr || !packet.transport) {
    return Invalid("RDM takes only state queries");
  }
  RdmQuery query;
  // The options of the Transport Descriptor: its address, for now.
  const wsc::TransportDescriptor& td = *packet.transport;
  if (td.addr_type == wsc::AddrType::kIpv4 && td.addr_data.size() >= 4) {
    // The port is not used: gateways listen on the Art-Net port.
    std::ranges::copy(td.addr_data.first(4), query.gateway.emplace().begin());
  } else if (td.addr_type != wsc::AddrType::kNone) {
    return Invalid("RDM over UDP needs an IPv4 address or none");
  }

  switch (state_query->type) {
    case wsc::QueryType::kDiscover:
      query.kind = RdmQuery::Kind::kDiscover;
      return query;
    case wsc::QueryType::kRdmGet:
      query.kind = RdmQuery::Kind::kGet;
      break;
    case wsc::QueryType::kRdmSet:
      query.kind = RdmQuery::Kind::kSet;
      break;
    default:
      return Invalid("not an RDM query");
  }
  if (absl::Status status = ParseTarget(state_query->target_id, query);
      !status.ok()) {
    return status;
  }
  if (state_query->extra.size() > rdm::kMaxData) {
    return Invalid(absl::StrCat("RDM data has at most ", rdm::kMaxData,
                                " bytes, not ", state_query->extra.size()));
  }
  query.data.assign(state_query->extra.begin(), state_query->extra.end());
  return query;
}

QueryAnswer FormatAnswer(const RdmQuery& /*query*/, RdmResult result) {
  const auto status = [&result] {
    switch (result.outcome) {
      case RdmResult::Outcome::kAck:
        return wsc::AnswerStatus::kSuccess;
      case RdmResult::Outcome::kNack:
        return wsc::AnswerStatus::kError;
      case RdmResult::Outcome::kTruncated:
        return wsc::AnswerStatus::kPartial;
      case RdmResult::Outcome::kNoAnswer:
        return wsc::AnswerStatus::kNotFound;
      case RdmResult::Outcome::kBusy:
        return wsc::AnswerStatus::kBusy;
    }
    return wsc::AnswerStatus::kError;
  }();
  return {.status = status,
          .format = wsc::AnswerFormat::kRaw,
          .data = std::move(result.data)};
}

QueryAnswer FormatAnswer(const RdmQuery& /*query*/,
                         std::span<const RdmDevice> devices) {
  QueryAnswer answer = {.status = wsc::AnswerStatus::kSuccess,
                        .format = wsc::AnswerFormat::kJson,
                        .data = {}};
  std::string text = "[";
  for (const RdmDevice& device : devices) {
    const std::string entry = RdmDeviceJson(device).dump();
    // With the comma and the closing bracket.
    if (text.size() + entry.size() + 2 > kMaxAnswer) {
      answer.status = wsc::AnswerStatus::kPartial;
      break;
    }
    if (text.size() > 1) text += ',';
    text += entry;
  }
  text += ']';
  answer.data.assign(text.begin(), text.end());
  return answer;
}

Json RdmDeviceJson(const RdmDevice& device) {
  const std::array<uint8_t, 4>& ip = device.port.ip;
  return {{"protocol", "rdm"},
          {"id", rdm::ToString(device.uid)},
          {"address",
           {{"ip", absl::StrCat(ip[0], ".", ip[1], ".", ip[2], ".", ip[3])},
            {"port_address", device.port.port_address}}}};
}

}  // namespace wsc_server

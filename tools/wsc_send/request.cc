#include "tools/wsc_send/request.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_split.h"
#include "libwsc/packet.h"
#include "libwsc/transport.h"
#include "libwsc/types.h"

namespace wsc_server::wsc_send {
namespace {

// A decimal number in [0, max].
absl::StatusOr<uint32_t> ParseNumber(std::string_view text, uint32_t max,
                                     std::string_view what) {
  uint32_t value = 0;
  if (!absl::SimpleAtoi(text, &value) || value > max) {
    return absl::InvalidArgumentError(
        absl::StrCat(what, " \"", text, "\" is not a number in 0-", max));
  }
  return value;
}

absl::StatusOr<std::vector<uint8_t>> EncodePacket(const wsc::Packet& packet) {
  // The header, a full universe and an IPv4 descriptor fit easily.
  std::vector<uint8_t> out(2048);
  const absl::StatusOr<size_t> size = wsc::Encode(packet, out);
  if (!size.ok()) return size.status();
  out.resize(*size);
  return out;
}

}  // namespace

absl::StatusOr<std::vector<uint8_t>> ParseValues(std::string_view text) {
  std::vector<uint8_t> values;
  for (const std::string_view item : absl::StrSplit(text, ',')) {
    const std::vector<std::string_view> parts = absl::StrSplit(item, '*');
    if (parts.size() > 2) {
      return absl::InvalidArgumentError(
          absl::StrCat("value \"", item, "\" has more than one '*'"));
    }
    const absl::StatusOr<uint32_t> value = ParseNumber(parts[0], 255, "value");
    if (!value.ok()) return value.status();
    uint32_t count = 1;
    if (parts.size() == 2) {
      const absl::StatusOr<uint32_t> n = ParseNumber(parts[1], 512, "count");
      if (!n.ok()) return n.status();
      count = *n;
    }
    values.insert(values.end(), count, static_cast<uint8_t>(*value));
  }
  return values;
}

absl::StatusOr<Dmx512Target> ParseDmx512Target(std::string_view iface,
                                               std::string_view dest) {
  Dmx512Target target;
  if (iface == "usb") {
    if (dest.empty()) return target;
    const std::vector<std::string_view> ids = absl::StrSplit(dest, ':');
    uint32_t vendor = 0;
    uint32_t product = 0;
    if (ids.size() != 2 || ids[0].size() != 4 || ids[1].size() != 4 ||
        !absl::SimpleHexAtoi(ids[0], &vendor) ||
        !absl::SimpleHexAtoi(ids[1], &product)) {
      return absl::InvalidArgumentError(
          absl::StrCat("USB ID \"", dest, "\" is not vvvv:pppp in hex"));
    }
    target.addr_type = wsc::AddrType::kUsb;
    target.address = {
        static_cast<uint8_t>(vendor >> 8), static_cast<uint8_t>(vendor),
        static_cast<uint8_t>(product >> 8), static_cast<uint8_t>(product)};
    return target;
  }
  if (iface == "serial") {
    target.iface = wsc::Iface::kSerial;
    if (dest.empty()) return target;
    const absl::StatusOr<uint32_t> index = ParseNumber(dest, 255, "port");
    if (!index.ok()) return index.status();
    target.addr_type = wsc::AddrType::kSerial;
    target.address = {static_cast<uint8_t>(*index)};
    return target;
  }
  return absl::InvalidArgumentError(
      absl::StrCat("--iface \"", iface, "\" is not usb or serial"));
}

absl::StatusOr<std::vector<uint8_t>> EncodeChannels(
    const ChannelsRequest& request, uint32_t id) {
  uint16_t flags =
      wsc::flags::kTransport | wsc::flags::kGateway | wsc::flags::kAck;
  wsc::TransportDescriptor td{.protocol = wsc::Protocol::kSacn,
                              .iface = wsc::Iface::kUdp,
                              .addr_type = wsc::AddrType::kNone,
                              .addr_data = {},
                              .params = {}};
  if (const auto* dmx = std::get_if<Dmx512Target>(&request.target)) {
    td.protocol = wsc::Protocol::kDmx512;
    td.iface = dmx->iface;
    td.addr_type = dmx->addr_type;
    td.addr_data = dmx->address;
  } else if (const auto& udp = std::get<UdpTarget>(request.target);
             udp.unicast) {
    td.protocol = udp.protocol;
    td.addr_type = wsc::AddrType::kIpv4;
    td.addr_data = *udp.unicast;
  } else {
    td.protocol = udp.protocol;
    flags |= wsc::flags::kMulticast;
  }
  td.params.push_back({.key = wsc::ParamKey::kPriority,
                       .value = std::span(&request.priority, 1)});
  const wsc::Packet packet{
      .header = {.flags = flags, .id = id},
      .transport = td,
      .body = wsc::StreamChannels{.universe = request.universe,
                                  .start_channel = request.start_channel,
                                  .values = request.values}};
  return EncodePacket(packet);
}

std::vector<uint8_t> EncodeKeepalive(uint32_t id) {
  // Cannot fail: no addresses, no values, id checked by the caller.
  return *EncodePacket(
      {.header = {.flags = 0, .id = id},
       .transport = std::nullopt,
       .body = wsc::StateQuery{
           .type = wsc::QueryType::kKeepalive, .target_id = {}, .extra = {}}});
}

bool IsFeedback(std::span<const uint8_t> message) {
  const absl::StatusOr<wsc::Packet> packet = wsc::Decode(message);
  if (!packet.ok()) return false;
  const auto* answer = std::get_if<wsc::StateAnswer>(&packet->body);
  return answer != nullptr && answer->query_id == 0;
}

absl::Status CheckReply(std::span<const uint8_t> reply, uint32_t id) {
  const absl::StatusOr<wsc::Packet> packet = wsc::Decode(reply);
  if (!packet.ok()) {
    return absl::DataLossError(
        absl::StrCat("undecodable reply: ", packet.status().message()));
  }
  if (const auto* answer = std::get_if<wsc::StateAnswer>(&packet->body);
      answer != nullptr && answer->query_id == id) {
    if (answer->status == wsc::AnswerStatus::kSuccess) {
      return absl::OkStatus();
    }
    return absl::UnknownError(
        absl::StrCat("STATE_ANSWER status ", static_cast<int>(answer->status)));
  }
  if (const auto* error = std::get_if<wsc::StateError>(&packet->body);
      error != nullptr && packet->header.id == id) {
    return absl::UnknownError(absl::StrCat(
        "STATE_ERROR 0x",
        absl::Hex(static_cast<uint16_t>(error->code), absl::kZeroPad4), ": ",
        error->message));
  }
  return absl::DataLossError(absl::StrCat(
      "unexpected ", wsc::TypeName(wsc::TypeOf(packet->body)), " reply"));
}

}  // namespace wsc_server::wsc_send

#include "src/usb_dmx/codec/enttec_pro.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/str_cat.h"

namespace wsc_server::usb_dmx::pro {
namespace {

constexpr size_t kMaxSlots = 512;
constexpr uint8_t kMaxPorts = 8;  // the masks of kDmxKingPortDirections

}  // namespace

absl::StatusOr<size_t> EncodeMessage(uint8_t label,
                                     std::span<const uint8_t> data,
                                     std::span<uint8_t> out) {
  if (data.size() > kMaxData) {
    return absl::InvalidArgumentError(
        absl::StrCat("Pro message data of ", data.size(), " bytes"));
  }
  const size_t size = kOverhead + data.size();
  if (out.size() < size) {
    return absl::InvalidArgumentError("Pro message buffer too small");
  }
  out[0] = kStartOfMessage;
  out[1] = label;
  out[2] = static_cast<uint8_t>(data.size() & 0xFF);
  out[3] = static_cast<uint8_t>(data.size() >> 8);
  std::ranges::copy(data, out.begin() + 4);
  out[size - 1] = kEndOfMessage;
  return size;
}

absl::StatusOr<size_t> EncodeDmx(uint8_t label, std::span<const uint8_t> slots,
                                 std::span<uint8_t> out) {
  if (slots.size() > kMaxSlots) {
    return absl::InvalidArgumentError(
        absl::StrCat("DMX frame of ", slots.size(), " slots"));
  }
  const size_t length = 1 + std::max(slots.size(), kMinSlots);
  const size_t size = kOverhead + length;
  if (out.size() < size) {
    return absl::InvalidArgumentError("Pro message buffer too small");
  }
  out[0] = kStartOfMessage;
  out[1] = label;
  out[2] = static_cast<uint8_t>(length & 0xFF);
  out[3] = static_cast<uint8_t>(length >> 8);
  out[4] = 0x00;  // START code
  std::ranges::copy(slots, out.begin() + 5);
  std::ranges::fill(out.first(size - 1).subspan(5 + slots.size()), 0);
  out[size - 1] = kEndOfMessage;
  return size;
}

void ProReader::Append(std::span<const uint8_t> bytes) {
  buffer_.insert(buffer_.end(), bytes.begin(), bytes.end());
}

std::optional<Message> ProReader::Next() {
  while (true) {
    const auto start = std::ranges::find(buffer_, kStartOfMessage);
    buffer_.erase(buffer_.begin(), start);  // garbage before the start byte
    if (buffer_.size() < 4) return std::nullopt;
    const size_t length = buffer_[2] | (size_t{buffer_[3]} << 8);
    if (length > kMaxData) {
      buffer_.erase(buffer_.begin());  // not a real start: resync
      continue;
    }
    if (buffer_.size() < kOverhead + length) return std::nullopt;
    if (buffer_[4 + length] != kEndOfMessage) {
      buffer_.erase(buffer_.begin());
      continue;
    }
    Message message{.label = buffer_[1],
                    .data = std::vector<uint8_t>(
                        buffer_.begin() + 4,
                        buffer_.begin() + static_cast<ptrdiff_t>(4 + length))};
    buffer_.erase(buffer_.begin(),
                  buffer_.begin() + static_cast<ptrdiff_t>(kOverhead + length));
    return message;
  }
}

absl::StatusOr<DmxKingIdentity> ParseDmxKingIdentity(
    std::span<const uint8_t> data) {
  if (data.size() <= 2) {  // QLC+ wants an ID and a name
    return absl::InvalidArgumentError("short DMXKing identity reply");
  }
  return DmxKingIdentity{.id = static_cast<uint16_t>(data[0] | (data[1] << 8)),
                         .name = std::string(data.begin() + 2, data.end())};
}

absl::StatusOr<uint8_t> ParseDmxKingPortCount(std::span<const uint8_t> data) {
  if (data.empty()) {
    return absl::InvalidArgumentError("empty DMXKing port count reply");
  }
  return data[0];
}

absl::StatusOr<std::vector<uint8_t>> ParseDmxKingOutputs(
    std::span<const uint8_t> data, uint8_t port_count) {
  if (data.size() < 4) {
    return absl::InvalidArgumentError("short DMXKing port direction reply");
  }
  std::vector<uint8_t> outputs;
  for (uint8_t port = 0; port < std::min(port_count, kMaxPorts); ++port) {
    if ((data[0] & (1U << port)) == 0) outputs.push_back(port);
  }
  return outputs;
}

}  // namespace wsc_server::usb_dmx::pro

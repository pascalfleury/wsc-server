#include "src/common/host_port.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "absl/algorithm/container.h"
#include "absl/status/status.h"
#include "absl/status/statusor.h"
#include "absl/strings/ascii.h"
#include "absl/strings/numbers.h"
#include "absl/strings/str_cat.h"
#include "absl/strings/str_join.h"
#include "absl/strings/str_split.h"
#include "absl/strings/strip.h"
#include "libwsc_server/asio.h"

namespace wsc_server {
namespace {

// RFC 1123 labels, with or without the root's dot at the end (DNS-SD
// reports "desk.local."); a last label of digits only would be an IPv4
// address (RFC 3696, section 2).
bool IsName(std::string_view host) {
  absl::ConsumeSuffix(&host, ".");
  if (host.empty() || host.size() > 253) return false;
  const std::vector<std::string_view> labels = absl::StrSplit(host, '.');
  for (const std::string_view label : labels) {
    if (label.empty() || label.size() > 63 || label.front() == '-' ||
        label.back() == '-' ||
        !absl::c_all_of(label, [](char c) {
          return absl::ascii_isalnum(static_cast<unsigned char>(c)) ||
                 c == '-';
        })) {
      return false;
    }
  }
  return !absl::c_all_of(labels.back(), [](char c) {
    return absl::ascii_isdigit(static_cast<unsigned char>(c));
  });
}

}  // namespace

absl::StatusOr<HostPort> ParseHostPort(std::string_view text) {
  const auto bad = [text] {
    return absl::InvalidArgumentError(absl::StrCat(
        "\"", text,
        "\" is not a.b.c.d:<port>, [IPv6 address]:<port> or <name>:<port>"));
  };
  const size_t colon = text.rfind(':');
  uint32_t port = 0;
  if (colon == std::string_view::npos ||
      !absl::SimpleAtoi(text.substr(colon + 1), &port) || port == 0 ||
      port > UINT16_MAX) {
    return bad();
  }
  std::string_view host = text.substr(0, colon);
  if (absl::ConsumePrefix(&host, "[")) {
    if (!absl::ConsumeSuffix(&host, "]") || !IsIpv6(host)) return bad();
  } else if (!ParseDotted(host) && !IsName(host)) {
    return bad();
  }
  return HostPort{.host = std::string(host),
                  .port = static_cast<uint16_t>(port)};
}

bool IsIpv6(std::string_view host) {
  std::error_code error;
  (void)asio::ip::make_address_v6(std::string(host), error);
  return !error;
}

std::string UrlHost(std::string_view host) {
  if (IsIpv6(host)) return absl::StrCat("[", host, "]");
  return std::string(host);
}

std::string Dotted(const std::array<uint8_t, 4>& address) {
  return absl::StrJoin(address, ".");
}

std::optional<std::array<uint8_t, 4>> ParseDotted(std::string_view text) {
  std::error_code error;
  const asio::ip::address_v4 address =
      asio::ip::make_address_v4(std::string(text), error);
  if (error) return std::nullopt;
  return address.to_bytes();
}

}  // namespace wsc_server

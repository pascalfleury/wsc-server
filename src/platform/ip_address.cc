#include "src/platform/ip_address.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "absl/strings/str_cat.h"

#if defined(_WIN32)
// clang-format off: winsock2.h must come before the other Windows headers.
#include <winsock2.h>
#include <ws2tcpip.h>
// clang-format on
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#endif

namespace wsc_server {
namespace {

template <size_t Size>
std::optional<std::array<uint8_t, Size>> Parse(int family,
                                               std::string_view text) {
  std::array<uint8_t, Size> address{};
  if (inet_pton(family, std::string(text).c_str(), address.data()) != 1) {
    return std::nullopt;
  }
  return address;
}

}  // namespace

std::optional<Ipv4Address> ParseIpv4(std::string_view text) {
  const auto bytes = Parse<4>(AF_INET, text);
  if (!bytes) return std::nullopt;
  return Ipv4Address{*bytes};
}

std::string ToString(const Ipv4Address& address) {
  return absl::StrCat(address[0], ".", address[1], ".", address[2], ".",
                      address[3]);
}

std::optional<std::array<uint8_t, 16>> ParseIpv6(std::string_view text) {
  const size_t zone = text.find('%');
  if (zone == text.size() - 1) return std::nullopt;
  return Parse<16>(AF_INET6, text.substr(0, zone));
}

}  // namespace wsc_server

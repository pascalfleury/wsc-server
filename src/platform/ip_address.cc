#include "src/platform/ip_address.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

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

std::optional<std::array<uint8_t, 4>> ParseIpv4(std::string_view text) {
  return Parse<4>(AF_INET, text);
}

std::optional<std::array<uint8_t, 16>> ParseIpv6(std::string_view text) {
  const size_t zone = text.find('%');
  if (zone == text.size() - 1) return std::nullopt;
  return Parse<16>(AF_INET6, text.substr(0, zone));
}

}  // namespace wsc_server

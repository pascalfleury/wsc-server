#ifndef WSC_SERVER_SRC_PLATFORM_IP_ADDRESS_H_
#define WSC_SERVER_SRC_PLATFORM_IP_ADDRESS_H_

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

// IP addresses from text, through the system's inet_pton, which is strict and
// the same on every system. Not asio::ip::make_address(): on Windows it calls
// WSAStringToAddressW, which also takes "10.0.1" and "10.0.0.5:80" (Boost
// ticket #11808, open since 2015).
namespace wsc_server {

// An IPv4 address in network byte order; prints as "a.b.c.d".
struct Ipv4Address : std::array<uint8_t, 4> {
  template <typename Sink>
  friend void AbslStringify(Sink& sink, const Ipv4Address& address) {
    sink.Append(ToString(address));
  }
  friend std::string ToString(const Ipv4Address& address);
};

// "a.b.c.d"; nullopt for anything else.
std::optional<Ipv4Address> ParseIpv4(std::string_view text);

// An IPv6 address without brackets; nullopt for anything else. A zone
// ("fe80::1%eth0") may follow, which inet_pton does not take; the result is
// without it.
std::optional<std::array<uint8_t, 16>> ParseIpv6(std::string_view text);

}  // namespace wsc_server

#endif  // WSC_SERVER_SRC_PLATFORM_IP_ADDRESS_H_
